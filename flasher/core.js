// SPDX-License-Identifier: GPL-2.0-only
// The web flasher without its page: images, USB, EEPROM. Does the same as tools/midi2x2.py.
// build.py puts DATA in front of this: the firmware, the I2C programs, and fingerprints.
"use strict";

const RAM_END = 0x1B40, CPUCS = 0x7F92, STATUS = 0x0300, BUFFER = 0x0400;
const EEPROM_SIZE = 32768, PAGE = 64;
const STOCK = ["0763:1001", "0763:1002"], BLANK = "0547:2131";
const OURS = ["0763:1003", "1209:0001"];

const hex4 = n => n.toString(16).padStart(4, "0");
const equal = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
const sleep = ms => new Promise(done => setTimeout(done, ms));
const fromBase64 = s => Uint8Array.from(atob(s), c => c.charCodeAt(0));

// Start of part in whole; it must be there exactly once. -1 if not.
function findOnce(whole, part) {
  let found = -1;
  for (let i = 0; i + part.length <= whole.length; i++) {
    if (part.every((x, k) => whole[i + k] === x)) {
      if (found >= 0) return -1;
      found = i;
    }
  }
  return found;
}

// ---------------------------------------------------------------- images

// {id, records: [[address, data], …]} of a complete EEPROM image.
function unpack(img) {
  if (img.length < 32 || img.length > EEPROM_SIZE || img[0] !== 0xB2) throw Error("This is not a firmware image.");
  const records = [];
  let p = 7;
  for (;;) {
    if (p + 4 > img.length) throw Error("The image is incomplete.");
    const n = (img[p] & 0x7F) << 8 | img[p + 1], a = img[p + 2] << 8 | img[p + 3], last = img[p] & 0x80;
    const data = img.slice(p + 4, p + 4 + n);
    if (n < 1 || n > 1023 || data.length !== n) throw Error("The image is damaged.");
    p += 4 + n;
    if (last) {
      if (a !== CPUCS || n !== 1 || data[0] !== 0) throw Error("The image is damaged.");
      return {id: hex4(img[1] | img[2] << 8) + ":" + hex4(img[3] | img[4] << 8), records, size: p};
    }
    if (a + n > RAM_END) throw Error("The image does not fit in the unit.");
    records.push([a, data]);
  }
}

function memoryOf(records) {
  const mem = new Uint8Array(RAM_END);
  for (const [a, data] of records) mem.set(data, a);
  return mem;
}

// Whether this memory holds this project's firmware: its 133 byte USB configuration is in there.
const isOurFirmware = mem => findOnce(mem, fromBase64(DATA.config)) >= 0;

// The same firmware with another USB ID and other names. The placeholders have the longest allowed
// text; a USB string starts with its own length, so a shorter text leaves the rest unused.
function makeImage({id, manufacturer, product, serial}) {
  id = id.toLowerCase();
  if (!/^[0-9a-f]{4}:[0-9a-f]{4}$/.test(id)) throw Error("A USB ID is two times four digits or letters a–f.");
  const [vid, pid] = id.split(":").map(s => parseInt(s, 16));
  if (STOCK.includes(id) || id === BLANK || !vid || !pid || vid === 0xFFFF || pid === 0xFFFF)
    throw Error("USB ID " + id + " cannot be used.");
  const img = fromBase64(DATA.template), ids = [vid & 255, vid >> 8, pid & 255, pid >> 8];
  img.set(ids, 1);
  const put = (what, placeholder, bytes) => {
    const at = findOnce(img, placeholder);
    if (at < 0) throw Error("The built-in firmware has no place for: " + what);
    img.set(bytes, at);
  };
  const device = [18, 1, 0x10, 1, 0, 0, 0, 64];
  put("USB ID", [...device, 255, 255, 255, 255], [...device, ...ids]);
  const text = (what, value, longest, allowed, filler) => {
    if (!allowed.test(value) || value.length > longest) throw Error(what + ": 1 to " + longest +
      (filler === "S" ? " letters and digits." : " plain characters, no accents."));
    const wide = s => [...s].flatMap(c => [c.charCodeAt(0), 0]);
    put(what, [2 + 2 * longest, 3, ...wide(filler.repeat(longest))],
      [2 + 2 * value.length, 3, ...wide(value.padEnd(longest, "\0"))]);
  };
  text("Manufacturer", manufacturer, 16, /^[ -~]+$/, "M");
  text("Name", product, 20, /^[ -~]+$/, "P");
  text("Serial number", serial, 8, /^[0-9A-Za-z]+$/, "S");
  if (unpack(img).id !== id) throw Error("The image could not be made.");
  return img;
}

// ---------------------------------------------------------------- USB

const idOf = device => hex4(device.vendorId) + ":" + hex4(device.productId);

class Unit {
  constructor(device) { this.device = device; this.id = idOf(device); }

  async open() {
    if (!this.device.opened) await this.device.open();
    // A unit without a driver (empty or original chip) may not be configured yet, and Chrome only
    // allows transfers to a configured device. Selecting its only configuration changes nothing in it.
    if (!this.device.configuration && this.device.configurations.length === 1)
      await this.device.selectConfiguration(this.device.configurations[0].configurationValue);
    if (STOCK.includes(this.id) || this.id === BLANK) return;
    // Any other ID: ask nothing unusual of it before it looks like our firmware from the outside…
    const d = this.device, bulk = [];
    for (const c of d.configurations) for (const i of c.interfaces) for (const a of i.alternates)
      if (a.interfaceClass === 1 && a.interfaceSubclass === 3)
        for (const e of a.endpoints) bulk.push(e.direction + e.endpointNumber + e.type);
    if (d.deviceClass !== 0 || d.configurations.length !== 1 || bulk.sort().join() !== "in1bulk,out1bulk")
      throw Error("This is not a MIDISPORT 2x2 with this firmware.");
    // …and do not change anything before its memory says so too.
    if (!isOurFirmware(await this.read(0, RAM_END)))
      throw Error("This is not a MIDISPORT 2x2 with this firmware. If flashing was just interrupted, unplug the unit and plug it in again.");
  }

  setup(addr) { return {requestType: "vendor", recipient: "device", request: 0xA0, value: addr, index: 0}; }

  async write(addr, data) {
    for (let i = 0; i < data.length; i += 64) {
      const part = Uint8Array.from(data.slice(i, i + 64));
      const r = await this.device.controlTransferOut(this.setup(addr + i), part);
      if (r.status !== "ok" || r.bytesWritten !== part.length) throw Error("USB write failed at " + hex4(addr + i) + ".");
    }
  }

  async read(addr, n) {
    const out = new Uint8Array(n);
    for (let i = 0; i < n; i += 64) {
      const k = Math.min(64, n - i);
      const r = await this.device.controlTransferIn(this.setup(addr + i), k);
      if (r.status !== "ok" || r.data.byteLength !== k) throw Error("USB read failed at " + hex4(addr + i) + ".");
      out.set(new Uint8Array(r.data.buffer, r.data.byteOffset, k), i);
    }
    return out;
  }

  stop() { return this.write(CPUCS, [1]); }
  start() { return this.write(CPUCS, [0]); }

  // Runs an image from RAM; unplugging undoes it.
  async run(img) {
    const {records} = unpack(img);
    await this.stop();
    for (const [a, data] of records) {
      await this.write(a, data);
      if (!equal(await this.read(a, data.length), data)) throw Error("Memory check failed. Unplug the unit and try again.");
    }
    try { await this.start(); } catch (e) { /* the unit may leave before it answers */ }
  }
}

// ---------------------------------------------------------------- EEPROM

// 8051 code that does one EEPROM action, made from what tools/midi2x2.py generates.
function i2cProgram(op, addr, n) {
  const {code, high, low, count} = DATA.i2c[op], out = fromBase64(code);
  if (high >= 0) { out[high] = addr >> 8; out[low] = addr & 255; }
  if (count >= 0) out[count] = n;
  return out;
}

class Eeprom {
  constructor(unit) { this.unit = unit; }

  async action(op, addr = 0, data = []) {
    const u = this.unit, code = i2cProgram(op, addr, data.length);
    await u.stop();
    await u.write(0, code);
    if (!equal(await u.read(0, code.length), code)) throw Error("Memory check failed. Unplug the unit and try again.");
    if (data.length) await u.write(BUFFER, data);
    await u.write(STATUS, [0, 0]);
    await u.start();
    let s;
    for (let i = 0; i < 100; i++) {
      await sleep(DATA.wait ?? 10);
      s = await u.read(STATUS, 2);
      if (s[0] === 0xAA || s[0] === 0xEE) break;
    }
    await u.stop();
    return s;
  }

  // The chip must answer where the AN2131 looks for large EEPROMs.
  async check() {
    const s = await this.action("p");
    if (s[0] !== 0xAA || (s[1] >> 3 & 3) !== 2)
      throw Error("No modified EEPROM chip found, so nothing was written. Was the chip replaced and pin 1 rewired?");
  }

  async read256(addr) {
    if ((await this.action("r", addr))[0] !== 0xAA) throw Error("Reading the EEPROM failed at " + hex4(addr) + ".");
    return this.unit.read(BUFFER, 256);
  }

  async read(n, progress = () => {}) {
    const out = new Uint8Array(Math.ceil(n / 256) * 256);
    for (let a = 0; a < n; a += 256) { out.set(await this.read256(a), a); progress(Math.min(1, (a + 256) / n)); }
    return out.slice(0, n);
  }

  async writePage(addr, data) {
    if ((await this.action("w", addr, data))[0] !== 0xAA) throw Error("Writing the EEPROM failed at " + hex4(addr) + ".");
    await sleep(DATA.wait ?? 10);          // the chip needs up to 5 ms per page
  }

  // Erases the boot header first and writes it last: interrupted at any point, the EEPROM holds
  // nothing that would start, and the unit can still be reached as a blank one.
  async writeImage(img, progress = () => {}) {
    const erased = new Uint8Array(PAGE).fill(255);
    await this.writePage(0, erased);
    if (!equal((await this.read256(0)).slice(0, PAGE), erased)) throw Error("The EEPROM cannot be erased. Nothing else was written.");
    for (let a = PAGE; a < img.length; a += PAGE) {
      await this.writePage(a, img.slice(a, a + PAGE));
      progress(Math.min(1, (a + PAGE) / img.length));
    }
    if (!equal((await this.read(img.length)).slice(PAGE), img.slice(PAGE)))
      throw Error("The EEPROM does not hold what was written. It was left empty; try again.");
    await this.writePage(0, img.slice(0, PAGE));
    for (let i = 0; i < 2; i++)
      if (!equal(await this.read(img.length), img)) throw Error("The final check failed. Do not unplug the unit; press Flash again.");
  }
}
