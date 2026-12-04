#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Tests of tools/midi2x2.py that need no hardware."""
import os
import sys
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import midi2x2 as t  # noqa: E402

MEM = {a: (a * 7) & 255 for a in list(range(0, 1500)) + list(range(0x1000, 0x1100))}
IMG = t.pack(MEM, 0x1209, 0x0001)


class FakeEeprom:
    """Loses power after a given number of page writes."""

    def __init__(self, old, writes=10**6):
        self.mem, self.left = bytearray(old.ljust(t.EEPROM_SIZE, b"\xff")), writes

    def write_page(self, addr, data):
        assert addr % t.PAGE == 0 and len(data) <= t.PAGE
        if not self.left:
            raise t.Problem("power lost")
        self.left -= 1
        self.mem[addr:addr + len(data)] = data

    def read256(self, addr):
        return bytes(self.mem[addr:addr + 256])

    def read_all(self, n):
        return bytes(self.mem[:n])


class Tests(unittest.TestCase):
    def test_round_trip(self):
        self.assertEqual(t.unpack(IMG), (0x1209, 0x0001, MEM))

    def test_damaged_images(self):
        for bad in (IMG[:-9], IMG + b"x", b"\xb2" * 500, b"", IMG[:-1] + b"\1", b"\xb0" + IMG[1:],
                    t.pack({0x1B3F: 1, 0x1B40: 2, 5: 5}, 1, 2)):
            with self.assertRaises(t.Problem):
                t.unpack(bad)

    def test_interrupted_write_never_boots(self):
        for old in (b"", IMG, t.pack(dict.fromkeys(range(3000), 9), 1, 2)):
            pages = -(-len(IMG) // t.PAGE)
            for n in range(1, pages + 1):
                e = FakeEeprom(old, n)
                with self.assertRaises(t.Problem):
                    t.write_image(e, IMG)
                self.assertEqual(e.mem[0], 0xFF, "header survived after %d writes" % n)
            e = FakeEeprom(old, pages + 1)
            t.write_image(e, IMG)
            self.assertEqual(e.mem[:len(IMG)], IMG)

    def test_bad_byte_is_caught_before_header(self):
        class Bad(FakeEeprom):
            def read_all(self, n):
                return super().read_all(n)[:-1] + b"\x55"
        e = Bad(b"")
        with self.assertRaises(t.Problem):
            t.write_image(e, IMG)
        self.assertEqual(e.mem[0], 0xFF)

    def test_hex_files(self):
        self.assertEqual(t.parse_ihx(":0100000005FA\n:00000001FF\n"), {0: 5})
        for bad in (":0100000005FB\n:00000001FF\n", ":0100000005FA\n", "hello\n"):
            with self.assertRaises(t.Problem):
                t.parse_ihx(bad)


unittest.main(verbosity=0)
