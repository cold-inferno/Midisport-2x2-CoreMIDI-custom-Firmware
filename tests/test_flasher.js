// SPDX-License-Identifier: GPL-2.0-only
// node test_flasher.js flasher.html: tests the web flasher with a simulated unit and EEPROM.
const fs = require("fs"), assert = require("assert");
const html = fs.readFileSync(process.argv[2], "utf8");
const script = html.split("<script>")[1].split("</script>")[0];
const f = new Function(script + "\nDATA.wait = 0; return {DATA, Unit, Eeprom, unpack, memoryOf, makeImage, isOurFirmware, i2cProgram, fromBase64};")();
const base = {id: "0763:1003", manufacturer: "DIY", product: "MIDI 2x2", serial: "A001"};

// An AN2131 that knows the I2C programs. Loses power after so many EEPROM page writes.
class Fake {
  constructor({id = "0763:1001", configured = true, chip = true, kind = 2, power = 1e9, old = null, spoil = -1} = {}) {
    [this.vendorId, this.productId] = id.split(":").map(x => parseInt(x, 16));
    this.ram = new Uint8Array(0x10000); this.rom = new Uint8Array(32768).fill(255);
    if (old) this.rom.set(old);
    Object.assign(this, {chip, kind, power, spoil, opened: false, touched: 0, writes: 0, deviceClass: 0, configurations: [], configuration: null});
    this.looksLikeOurs();
    if (configured) this.configuration = this.configurations[0];
  }
  looksLikeOurs() {
    this.configurations = [{configurationValue: 1, interfaces: [{alternates: [{interfaceClass: 1, interfaceSubclass: 3, endpoints:
      [{direction: "out", endpointNumber: 1, type: "bulk"}, {direction: "in", endpointNumber: 1, type: "bulk"}]}]}]}];
  }
  async open() { this.opened = true; }
  async selectConfiguration(n) { assert.equal(n, 1); this.configuration = this.configurations[0]; }
  configured() { if (!this.configuration) throw Error("The transfer was not allowed."); }
  async controlTransferIn(s, n) {
    this.touched++; this.configured();
    assert(s.requestType === "vendor" && s.recipient === "device" && s.request === 0xA0 && n <= 64);
    return {status: "ok", data: new DataView(this.ram.slice(s.value, s.value + n).buffer)};
  }
  async controlTransferOut(s, data) {
    this.touched++; this.writes++; this.configured();
    assert(s.request === 0xA0 && data.length <= 64);
    if (s.value === 0x7F92) { if (data[0] === 0 && this.ram[0x7F92] === 1) this.ram[0x7F92] = 0, this.execute(); else this.ram[0x7F92] = data[0]; }
    else { assert(this.ram[0x7F92] === 1, "write to a running CPU"); this.ram.set(data, s.value); }
    return {status: "ok", bytesWritten: data.length};
  }
  execute() {
    for (const op of "prw") {
      const p = f.DATA.i2c[op], size = f.fromBase64(p.code).length;
      const addr = p.high < 0 ? 0 : this.ram[p.high] << 8 | this.ram[p.low], n = p.count < 0 ? 0 : this.ram[p.count];
      if (Buffer.compare(Buffer.from(this.ram.slice(0, size)), Buffer.from(f.i2cProgram(op, addr, n)))) continue;
      this.ram[0x301] = this.kind << 3;
      if (!this.chip) { this.ram[0x300] = 0xEE; return; }
      if (op === "r") this.ram.set(this.rom.slice(addr, addr + 256), 0x400);
      if (op === "w") {
        if (!this.power--) throw Error("power lost");
        assert(addr % 64 === 0 && n >= 1 && n <= 64);
        for (let i = 0; i < n; i++) this.rom[addr + i] = this.ram[0x400 + i] ^ (addr + i === this.spoil ? 1 : 0);
      }
      this.ram[0x300] = 0xAA;
      return;
    }
    this.started = true;
  }
}
const same = (a, b) => assert.deepStrictEqual(Buffer.from(a), Buffer.from(b));
const usbString = (mem, text) => Buffer.from(mem).includes(Buffer.from([2 + 2 * text.length, 3, ...Buffer.from(text, "utf16le")]));

const tests = {
  "identity is filled in": () => {
    for (const x of [base, {id: "ABCD:0042", manufacturer: "M".repeat(16), product: "P".repeat(20), serial: "S".repeat(8)},
        {id: "0763:1003", manufacturer: "a", product: "b", serial: "c"}]) {
      const img = f.makeImage(x), u = f.unpack(img), mem = f.memoryOf(u.records), [v, p] = x.id.split(":").map(s => parseInt(s, 16));
      assert.equal(u.id, x.id.toLowerCase()); assert.equal(u.size, img.length); assert(f.isOurFirmware(mem));
      for (const s of [x.manufacturer, x.product, x.serial]) assert(usbString(mem, s));
      assert(Buffer.from(mem).includes(Buffer.from([18, 1, 0x10, 1, 0, 0, 0, 64, v & 255, v >> 8, p & 255, p >> 8])));
    }
  },
  "only the identity changes": () => {
    const a = f.fromBase64(f.DATA.template), b = f.makeImage(base);
    assert.equal(a.length, b.length);
    const changed = [...a].filter((x, i) => x !== b[i]).length;
    assert(changed > 10 && changed <= 4 + 4 + 3 + 44, "changed " + changed);
  },
  "bad identities are refused": () => {
    for (const bad of [{id: "0763:1001"}, {id: "0763:1002"}, {id: "0547:2131"}, {id: "0000:0001"}, {id: "ffff:ffff"}, {id: "12:34"}, {id: ""},
        {product: ""}, {product: "x".repeat(21)}, {product: "é"}, {manufacturer: "x".repeat(17)}, {serial: "a b"}, {serial: "123456789"}])
      assert.throws(() => f.makeImage({...base, ...bad}), undefined, JSON.stringify(bad));
  },
  "damaged images are refused": () => {
    const img = f.makeImage(base), tooHigh = img.slice();
    tooHigh[9] = 0x1C;                     // first record now lies beyond RAM
    for (const bad of [img.slice(0, -9), new Uint8Array(500).fill(0xB2), new Uint8Array(0), [0xB0, ...img.slice(1)], [...img.slice(0, -1), 1], tooHigh])
      assert.throws(() => f.unpack(Uint8Array.from(bad)));
  },
  "try loads everything and writes no EEPROM": async () => {
    const d = new Fake({configured: false}), u = new f.Unit(d), img = f.makeImage(base);
    await u.open(); await u.run(img);
    assert(d.started);
    for (const [a, x] of f.unpack(img).records) same(d.ram.slice(a, a + x.length), x);
    assert(d.rom.every(x => x === 255));
  },
  "flash, verify and backup": async () => {
    const d = new Fake({id: "0547:2131", configured: false}), u = new f.Unit(d), e = new f.Eeprom(u), img = f.makeImage(base);
    await u.open(); await e.check(); await e.writeImage(img);
    same(d.rom.slice(0, img.length), img);
    same(await e.read(32768), d.rom);
    assert.equal(f.unpack(await e.read(32768)).size, img.length);
  },
  "no modified chip: nothing written": async () => {
    for (const x of [{chip: false}, {kind: 1}, {kind: 0}])
      await assert.rejects(new f.Eeprom(new f.Unit(new Fake(x))).check());
  },
  "power loss never leaves a bootable half image": async () => {
    const img = f.makeImage(base), pages = Math.ceil(img.length / 64);
    for (let n = 1; n <= pages; n++) {
      const d = new Fake({old: f.makeImage({...base, product: "old"}), power: n});
      await assert.rejects(new f.Eeprom(new f.Unit(d)).writeImage(img));
      assert.equal(d.rom[0], 0xFF, "header survived after " + n);
    }
  },
  "a wrong byte is caught": async () => {
    const img = f.makeImage(base);
    for (const spoil of [70, 1000, img.length - 1]) {
      const d = new Fake({spoil});
      await assert.rejects(new f.Eeprom(new f.Unit(d)).writeImage(img));
      assert.equal(d.rom[0], 0xFF);
    }
    // the header page goes wrong, but only when it is written last
    const d = new Fake(), write = d.execute;
    d.execute = function () { write.call(this); if (this.rom[0] === 0xB2) this.rom[5] ^= 1; };
    await assert.rejects(new f.Eeprom(new f.Unit(d)).writeImage(img), /final check/);
  },
  "other devices are not touched": async () => {
    const other = new Fake({id: "1234:5678"}); other.configurations = [];
    await assert.rejects(new f.Unit(other).open()); assert.equal(other.touched, 0);
    const twoConfigs = new Fake({id: "1234:5678"}); twoConfigs.configurations.push(twoConfigs.configurations[0]);
    await assert.rejects(new f.Unit(twoConfigs).open()); assert.equal(twoConfigs.touched, 0);
    const vendor = new Fake({id: "1234:5678"}); vendor.deviceClass = 255;
    await assert.rejects(new f.Unit(vendor).open()); assert.equal(vendor.touched, 0);
    const midi = new Fake({id: "1234:5678"});
    await assert.rejects(new f.Unit(midi).open()); assert.equal(midi.writes, 0);
    const ours = new Fake({id: "1234:5678"});
    for (const [a, x] of f.unpack(f.makeImage(base)).records) ours.ram.set(x, a);
    await new f.Unit(ours).open(); assert.equal(ours.writes, 0);
    // still recognised after an EEPROM action replaced the start of its memory
    await new f.Eeprom(new f.Unit(ours)).read256(0);
    await new f.Unit(ours).open();
  },
};
(async () => {
  let failed = 0;
  for (const [name, test] of Object.entries(tests)) {
    try { await test(); console.log("ok   " + name); } catch (e) { failed++; console.log("FAIL " + name + "\n" + e.stack); }
  }
  process.exit(failed ? 1 : 0);
})();
