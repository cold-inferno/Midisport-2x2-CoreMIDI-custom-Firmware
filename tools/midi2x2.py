#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build, try and flash firmware for the original MIDISPORT 2x2 (AN2131 chip).

  midi2x2.py list                          show supported units; changes nothing
  midi2x2.py pack <fw.ihx> <out.bin> VID PID   make an EEPROM image
  midi2x2.py try <fw.bin>                  run an image from RAM; unplug to undo
  midi2x2.py detect                        check the EEPROM
  midi2x2.py dump <out.bin>                save the EEPROM (24LC256)
  midi2x2.py write <fw.bin>                write and verify the EEPROM (24LC256)
  midi2x2.py verify <fw.bin>               compare the EEPROM with an image

Options:
  --blank   accept 0547:2131, an AN2131 without a usable EEPROM. Any AN2131 device can show
            up like that, so only use it when you know it is your 2x2.
  --yes     do not ask before writing

Connect only ONE unit for anything but 'list' and 'pack'. All other commands except 'list' stop
the running firmware: unplug the unit and plug it in again afterwards.
Needs Python 3 and libusb 1.0. Only tested on macOS.
"""
import ctypes as C
import ctypes.util
import hashlib
import os
import sys
import time

RAM_END = 0x1B40            # AN2131SC internal RAM
CPUCS = 0x7F92              # bit 0 holds the CPU in reset
EEPROM_SIZE = 32768         # 24LC256
PAGE = 64
STOCK = {(0x0763, 0x1001): "MIDISPORT 2x2, original chip",
         (0x0763, 0x1002): "MIDISPORT 2x2, original firmware loaded"}
BLANK = (0x0547, 0x2131)
OURS = {(0x0763, 0x1003): "this firmware",
        (0x1209, 0x0001): "this firmware, pid.codes test ID"}


class Problem(Exception):
    pass


# ---------------------------------------------------------------- images

def parse_ihx(text):
    mem, eof = {}, False
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip():
            continue
        try:
            b = bytes.fromhex(line.strip()[1:])
        except ValueError:
            b = b""
        if line[0] != ":" or len(b) < 5 or sum(b) & 255 or len(b) != b[0] + 5:
            raise Problem("bad hex file, line %d" % number)
        if b[3] == 1:
            eof = True
        elif b[3] == 0:
            for i, x in enumerate(b[4:-1]):
                mem[(b[1] << 8 | b[2]) + i] = x
        else:
            raise Problem("unsupported record, line %d" % number)
    if not eof or not mem or max(mem) >= RAM_END:
        raise Problem("hex file is incomplete or does not fit")
    return mem


def pack(mem, vid, pid):
    """AN2131 'B2' boot image: header, RAM records, and a last record that starts the CPU."""
    img = bytearray([0xB2, vid & 255, vid >> 8, pid & 255, pid >> 8, 0x00, 0x02])
    addresses = sorted(mem)
    i = 0
    while i < len(addresses):
        j = i
        while j + 1 < len(addresses) and addresses[j + 1] == addresses[j] + 1 and j - i < 1022:
            j += 1
        n, a = j - i + 1, addresses[i]
        img += bytes([n >> 8, n & 255, a >> 8, a & 255]) + bytes(mem[k] for k in addresses[i:j + 1])
        i = j + 1
    return bytes(img + bytes([0x80, 0x01, CPUCS >> 8, CPUCS & 255, 0x00]))


def unpack(img):
    """(vid, pid, memory) of a complete image, else Problem."""
    if not 32 <= len(img) <= EEPROM_SIZE or img[0] != 0xB2:
        raise Problem("not an AN2131 boot image")
    mem, p = {}, 7
    while True:
        if p + 4 > len(img):
            raise Problem("image is truncated")
        n, a, last = (img[p] & 0x7F) << 8 | img[p + 1], img[p + 2] << 8 | img[p + 3], img[p] & 0x80
        data = img[p + 4:p + 4 + n]
        if not 1 <= n <= 1023 or len(data) != n:
            raise Problem("bad record in image")
        p += 4 + n
        if last:
            if a != CPUCS or data != b"\0" or p != len(img):
                raise Problem("bad last record in image")
            return img[1] | img[2] << 8, img[3] | img[4] << 8, mem
        if a + n > RAM_END:
            raise Problem("image does not fit in RAM")
        for k, x in enumerate(data):
            mem[a + k] = x


def load_image(path):
    with open(path, "rb") as f:
        img = f.read()
    vid, pid, mem = unpack(img)
    descriptor = bytes(mem.get(a, 0) for a in range(RAM_END)).find(bytes(
        [18, 1, 0x10, 1, 0, 0, 0, 64, vid & 255, vid >> 8, pid & 255, pid >> 8]))
    if descriptor < 0:
        raise Problem("no firmware for this hardware with USB ID %04x:%04x in the image" % (vid, pid))
    print("image: %04x:%04x, %d bytes, sha256 %s" % (vid, pid, len(img), hashlib.sha256(img).hexdigest()))
    return img, (vid, pid), mem


# ---------------------------------------------------------------- USB

class Unit:
    """The one connected unit. Memory access uses the AN2131's built-in request 0xA0."""

    def __init__(self, extra_ids=(), blank=False):
        self.lib = open_libusb()
        self.ctx = C.c_void_p()
        if self.lib.libusb_init(C.byref(self.ctx)):
            raise Problem("libusb does not start")
        units = [u for u in scan(self.lib, self.ctx, extra_ids)]
        if not units:
            raise Problem("no supported unit found")
        if len(units) > 1:
            raise Problem("%d units connected; leave only one plugged in" % len(units))
        dev, ids, what = units[0]
        if ids == BLANK and not blank:
            raise Problem("found an AN2131 without a usable EEPROM; if it is your 2x2, add --blank")
        self.h = C.c_void_p()
        err = self.lib.libusb_open(dev, C.byref(self.h))
        if err:
            raise Problem("cannot open the unit (libusb error %d)" % err)
        print("unit: %04x:%04x, %s" % (ids + (what,)))

    def _transfer(self, kind, addr, buf, n):
        r = self.lib.libusb_control_transfer(self.h, kind, 0xA0, addr, 0, buf, n, 1000)
        if r != n:
            raise Problem("USB transfer failed at %04x (%d)" % (addr, r))

    def write(self, addr, data):
        for i in range(0, len(data), 64):
            part = bytes(data[i:i + 64])
            self._transfer(0x40, addr + i, C.create_string_buffer(part, len(part)), len(part))

    def read(self, addr, n):
        out = b""
        for i in range(0, n, 64):
            k = min(64, n - i)
            buf = C.create_string_buffer(k)
            self._transfer(0xC0, addr + i, buf, k)
            out += buf.raw
        return out

    def stop(self):
        self.write(CPUCS, b"\1")

    def start(self):
        self.write(CPUCS, b"\0")


def open_libusb():
    names = [os.environ.get("LIBUSB"), "/opt/homebrew/lib/libusb-1.0.dylib",
             "/usr/local/lib/libusb-1.0.dylib", ctypes.util.find_library("usb-1.0")]
    for name in names:
        try:
            if name:
                lib = C.CDLL(name)
                break
        except OSError:
            pass
    else:
        raise Problem("libusb 1.0 not found (macOS: brew install libusb)")
    p = C.c_void_p
    lib.libusb_get_device_list.argtypes = [p, C.POINTER(C.POINTER(p))]
    lib.libusb_get_device_list.restype = C.c_ssize_t
    lib.libusb_get_device_descriptor.argtypes = [p, p]
    lib.libusb_open.argtypes = [p, C.POINTER(p)]
    lib.libusb_control_transfer.argtypes = [p, C.c_uint8, C.c_uint8, C.c_uint16, C.c_uint16, p,
                                            C.c_uint16, C.c_uint]
    return lib


def scan(lib, ctx, extra_ids=()):
    known = dict(OURS)
    known.update(STOCK)
    known[BLANK] = "AN2131 without a usable EEPROM"
    for ids in extra_ids:
        known.setdefault(ids, "same USB ID as the image")
    devices = C.POINTER(C.c_void_p)()
    found = []
    for i in range(lib.libusb_get_device_list(ctx, C.byref(devices))):
        d = C.create_string_buffer(18)
        if lib.libusb_get_device_descriptor(devices[i], d):
            continue
        ids = (d.raw[8] | d.raw[9] << 8, d.raw[10] | d.raw[11] << 8)
        if ids in known:
            found.append((devices[i], ids, known[ids]))
    return found


# ---------------------------------------------------------------- EEPROM

I2CS, I2DAT = 0x7FA5, 0x7FA6
STATUS, BUFFER = 0x0300, 0x0400
EEPROM = 0xA2               # I2C write address: A2 A1 A0 = 0 0 1


def i2c_program(op, addr, n):
    """8051 code to run in the unit: 'r' reads 256 bytes into BUFFER, 'w' writes n bytes of BUFFER
    (within one page), 'p' only asks whether a chip answers at I2C address addr.
    STATUS becomes AA (done) or EE (no answer); STATUS+1 gets the first I2CS value."""
    code, labels, fixes = bytearray(), {}, []

    def emit(*b):
        code.extend(b)

    def label(x):
        labels[x] = len(code)

    def rel(x):
        fixes.append((len(code), x, "rel"))
        code.append(0)

    def call(x):
        emit(0x12)
        fixes.append((len(code), x, "abs"))
        code.extend(b"\0\0")

    def dptr(a):
        emit(0x90, a >> 8, a & 255)

    def put(a, v):                       # xdata[a] = v
        dptr(a)
        emit(0x74, v, 0xF0)

    def send(v):
        put(I2DAT, v)
        call("wait_done")
        call("check_ack")

    put(STATUS, 1)
    label("wait_stop")
    dptr(I2CS)
    emit(0xE0, 0x20, 0xE6)
    rel("wait_stop")
    dptr(I2CS)
    emit(0xE0)
    dptr(STATUS + 1)
    emit(0xF0)
    put(I2CS, 0x80)                      # start
    send(EEPROM if op != "p" else addr)
    if op != "p":
        send(addr >> 8)
        send(addr & 255)
    if op == "r":
        put(I2CS, 0x80)                  # repeated start
        send(EEPROM | 1)
        dptr(I2DAT)
        emit(0xE0)                       # dummy read starts the first transfer
        emit(0x78, 0)
        label("loop")
        call("wait_done")
        emit(0xB8, 0xFE)                 # before the last byte but one: LASTRD
        rel("not_fe")
        emit(0x74, 0x20, 0xF0)
        label("not_fe")
        emit(0xB8, 0xFF)                 # before the last byte: STOP
        rel("not_ff")
        emit(0x74, 0x40, 0xF0)
        label("not_ff")
        dptr(I2DAT)
        emit(0xE0, 0x75, 0x83, BUFFER >> 8, 0x88, 0x82, 0xF0, 0x08, 0xB8, 0)
        rel("loop")
    else:
        if op == "w":
            emit(0x78, 0)
            label("loop")
            emit(0x75, 0x83, BUFFER >> 8, 0x88, 0x82, 0xE0)
            dptr(I2DAT)
            emit(0xF0)
            call("wait_done")
            call("check_ack")
            emit(0x08, 0xB8, n)
            rel("loop")
        put(I2CS, 0x40)                  # stop
    put(STATUS, 0xAA)
    label("end")
    emit(0x80)
    rel("end")
    label("wait_done")
    emit(0x7E, 2)
    label("delay_outer")
    emit(0x7F, 0)
    label("delay_inner")
    emit(0xDF)
    rel("delay_inner")
    emit(0xDE)
    rel("delay_outer")
    dptr(I2CS)
    label("poll")
    emit(0xE0, 0x30, 0xE0)
    rel("poll")
    emit(0x22)
    label("check_ack")
    dptr(I2CS)
    emit(0xE0, 0x30, 0xE1)
    rel("no_ack")
    emit(0x22)
    label("no_ack")
    put(I2CS, 0x40)
    put(STATUS, 0xEE)
    label("failed")
    emit(0x80)
    rel("failed")
    for pos, x, kind in fixes:
        target = labels[x]
        if kind == "rel":
            d = target - pos - 1
            assert -128 <= d < 128
            code[pos] = d & 255
        else:
            code[pos], code[pos + 1] = target >> 8, target & 255
    assert len(code) < STATUS
    return bytes(code)


class Eeprom:
    def __init__(self, unit):
        self.unit = unit

    def run(self, op, addr=0, data=b""):
        u = self.unit
        u.stop()
        code = i2c_program(op, addr, len(data))
        u.write(0, code)
        if u.read(0, len(code)) != code:
            raise Problem("RAM check failed")
        if data:
            u.write(BUFFER, data)
        u.write(STATUS, b"\0\0")
        u.start()
        for _ in range(100):
            time.sleep(.01)
            s = u.read(STATUS, 2)
            if s[0] in (0xAA, 0xEE):
                break
        u.stop()
        return s

    def check(self):
        """The chip must answer at the address the AN2131 boots large EEPROMs from."""
        s = self.run("p", EEPROM)
        kind = (s[1] >> 3) & 3
        print("EEPROM: %s, AN2131 sees %s" % (
            "answers at 001" if s[0] == 0xAA else "no answer at 001",
            {0: "none", 1: "a small one", 2: "a large one"}.get(kind, "an unknown kind")))
        if s[0] != 0xAA or kind != 2:
            raise Problem("no large EEPROM at address 001; nothing was written. See docs/hardware.md")

    def read256(self, addr):
        s = self.run("r", addr)
        if s[0] != 0xAA:
            raise Problem("EEPROM read failed at %04x" % addr)
        return self.unit.read(BUFFER, 256)

    def read_all(self, n):
        return b"".join(self.read256(a) for a in range(0, n, 256))[:n]

    def write_page(self, addr, data):
        if self.run("w", addr, data)[0] != 0xAA:
            raise Problem("EEPROM write failed at %04x" % addr)
        time.sleep(.01)                  # the chip needs up to 5 ms per page


def write_image(eeprom, img):
    """Erase the boot header first and write it last: interrupted at any point, the EEPROM holds no
    image that would start, and the unit can still be reached as 0547:2131."""
    erased = b"\xff" * PAGE
    eeprom.write_page(0, erased)
    if eeprom.read256(0)[:PAGE] != erased:
        raise Problem("could not erase the header; nothing else was written")
    for a in range(PAGE, len(img), PAGE):
        eeprom.write_page(a, img[a:a + PAGE])
    if len(img) > PAGE and eeprom.read_all(len(img))[PAGE:] != img[PAGE:]:
        raise Problem("verify failed; header left erased")
    eeprom.write_page(0, img[:PAGE])


def verify_image(eeprom, img):
    for n in (1, 2):
        data = eeprom.read_all(len(img))
        wrong = sum(x != y for x, y in zip(data, img))
        print("read %d: %d of %d bytes match" % (n, len(img) - wrong, len(img)))
        if wrong:
            raise Problem("EEPROM does not match the image")


# ---------------------------------------------------------------- commands

def main(argv):
    options = {a for a in argv if a.startswith("--")}
    args = [a for a in argv if not a.startswith("--")]
    cmd = args[0] if args else ""
    count = {"list": 1, "pack": 5, "try": 2, "detect": 1, "dump": 2, "write": 2, "verify": 2}
    if count.get(cmd) != len(args) or options - {"--blank", "--yes"}:
        sys.exit(__doc__)
    blank = "--blank" in options

    if cmd == "list":
        lib, ctx = open_libusb(), C.c_void_p()
        lib.libusb_init(C.byref(ctx))
        units = scan(lib, ctx)
        for _, ids, what in units:
            print("%04x:%04x  %s" % (ids + (what,)))
        if not units:
            print("no supported unit found")
        return
    if cmd == "pack":
        vid, pid = int(args[3], 16), int(args[4], 16)
        with open(args[1]) as f:
            mem = parse_ihx(f.read())
        img = pack(mem, vid, pid)
        if unpack(img) != (vid, pid, mem):
            raise Problem("internal error: image does not read back")
        with open(args[2], "wb") as f:
            f.write(img)
        load_image(args[2])
        return
    img, ids, mem = load_image(args[1]) if cmd in ("try", "write", "verify") else (None, None, None)
    if cmd == "dump" and os.path.exists(args[1]):
        raise Problem("%s exists; not overwriting it" % args[1])
    unit = Unit([ids] if ids else [], blank)
    if cmd == "try":
        unit.stop()
        for a in sorted(mem):
            if a % 64 and a - 1 in mem:
                continue
            n = 1
            while n < 64 and a + n in mem and (a + n) % 64:
                n += 1
            data = bytes(mem[a + k] for k in range(n))
            unit.write(a, data)
            if unit.read(a, n) != data:
                raise Problem("RAM check failed at %04x" % a)
        unit.start()
        print("running from RAM; unplug the unit to undo")
        return
    eeprom = Eeprom(unit)
    eeprom.check()
    if cmd == "detect":
        a, b = eeprom.read256(0), eeprom.read256(0)
        print("first bytes: %s" % a[:16].hex(" "))
        print("two reads %s" % ("agree" if a == b else "DIFFER: check the wiring"))
    elif cmd == "dump":
        data = eeprom.read_all(EEPROM_SIZE)
        with open(args[1], "xb") as f:
            f.write(data)
        print("saved, sha256 %s" % hashlib.sha256(data).hexdigest())
    elif cmd == "write":
        if "--yes" not in options and input("Overwrite the EEPROM? Type yes: ") != "yes":
            raise Problem("nothing was written")
        write_image(eeprom, img)
        verify_image(eeprom, img)
        print("written")
    else:
        verify_image(eeprom, img)
    print("unplug the unit and plug it in again")


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (Problem, OSError, ValueError) as e:
        sys.exit("error: %s" % e)
