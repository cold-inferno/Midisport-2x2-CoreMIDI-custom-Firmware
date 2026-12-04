#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""build.py <template image> <out.html>: the web flasher as one file. Run by 'make flasher'."""
import base64
import json
import os
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import midi2x2 as t  # noqa: E402


def b64(b):
    return base64.b64encode(b).decode()


def program(op):
    """The I2C program with the places of its address and byte count."""
    def make(addr, n):
        return t.i2c_program(op, t.EEPROM if op == "p" else addr, n)

    def place(a, b):
        diff = [i for i, (x, y) in enumerate(zip(a, b)) if x != y]
        assert len(a) == len(b) and len(diff) <= 1
        return diff[0] if diff else -1
    base = make(0, 64)
    p = {"code": b64(base), "high": place(base, make(0x100, 64)), "low": place(base, make(1, 64)),
         "count": place(base, make(0, 1))}
    for addr in range(0, t.EEPROM_SIZE, 64):        # prove that filling in gives the real program
        for n in (1, 13, 64):
            code = bytearray(base)
            for where, value in ((p["high"], addr >> 8), (p["low"], addr & 255), (p["count"], n)):
                if where >= 0:
                    code[where] = value
            assert bytes(code) == make(addr, n)
    return p


def data(template):
    mem = t.unpack(template)[2]
    ram = bytes(mem.get(a, 0) for a in range(t.RAM_END))
    start = ram.index(bytes([9, 2, 133, 0, 2, 1, 0]))
    return {"template": b64(template), "config": b64(ram[start:start + 133]),
            "i2c": {op: program(op) for op in "prw"}}


def build(template):
    def text(name):
        with open(os.path.join(HERE, name), encoding="utf-8") as f:
            return f.read()
    return text("page.html").replace("/*DATA*/", "const DATA = %s;" % json.dumps(data(template))
                                     ).replace("/*CORE*/", text("core.js"))


if __name__ == "__main__":
    with open(sys.argv[1], "rb") as f:
        html = build(f.read())
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(html)
    print("%s, %d bytes" % (sys.argv[2], len(html.encode())))
