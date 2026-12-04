# The modification

The unit's firmware does not fit in the original 24LC02B (256 bytes). You replace it with a
24LC256, which has to answer at another address. That takes one bent pin and one wire.

**Keep the original chip.** Putting it back undoes everything.

## You need

- a 24LC256 in DIP-8 (`24LC256-I/P`); see "Other EEPROM sizes" below
- a soldering iron, a short piece of wire (a cut-off resistor leg is fine), a multimeter

![The unit before opening](photos/01-closed.jpg)

## Check your unit first

Unplug USB and all MIDI cables and open the unit by removing its four small screws.

![Removing the screws](photos/02-screws.jpg)

The big chip must say AN2131. The EEPROM is the small 8-pin chip in a socket next to it: note which
way its notch points, then pull it straight up.

![The opened unit; the tweezers point at the EEPROM](photos/03-opened.jpg)
![Pulling the original chip](photos/04-remove-chip.jpg)
![The empty socket](photos/05-empty-socket.jpg)

Measured from the socket on the unit we checked:

| Socket pin | Connected to |
|---|---|
| 2, 3, 4, 7 | ground |
| 8 | supply |
| 1 | neither ground nor supply |

Check that yours is the same. If pin 7 is not grounded the chip is write-protected; if 2 or 3 is
not grounded the address is wrong. Stop and ask in that case.

## Prepare the 24LC256

Seen from above, notch at the top:

```
                 notch
              ┌───╮_╭───┐
  A0   1 BENT ┤●        ├ 8   VCC
  A1   2      ┤ 24LC256 ├ 7   WP
  A2   3      ┤         ├ 6   SCL
  GND  4      ┤         ├ 5   SDA
              └─────────┘

      wire: pin 1 to pin 8
```

1. Bend pin 1 outward, once and gently, so it stays out of the socket.
2. Solder the wire from pin 1 to pin 8, high up, so pin 8 still fits the socket. Lay it over the
   top of the chip, not across other pins; a bare wire is fine as long as it touches nothing else.
3. Measure on the chip: 1 to 8 connected, 4 to 8 **not** connected, 1 to 4 **not** connected.
4. Insert it with the notch the same way as the old chip. Pin 1 must touch nothing.
5. Plug in USB only. If anything gets warm or smells, unplug at once.

![The new chip](photos/06-24lc256.jpg)
![Soldering the wire to pin 1](photos/07-soldering.jpg)
![Finished: pin 1 bent out and joined to pin 8](photos/08-chip-wired.jpg)
![The chip in the socket](photos/09-chip-in-socket.jpg)

The pin has to stay bent and wired as long as this chip is used.

**Never join pins 1 and 8 of the socket itself** instead.

Pin 1 high gives the chip address 001, where the AN2131 looks for large EEPROMs; at 000 it expects
a small one. With an empty chip the unit shows up as `0547:2131`, which is expected.
Continue with the web flasher or "Make it permanent" in the [README](../README.md).

![Flashed and working](photos/10-working.jpg)

## Other EEPROM sizes

Any I2C EEPROM in DIP-8 that uses two address bytes and the same pins should work, as long as the
firmware (about 5.5 KB) fits. The flasher writes 64 bytes at a time, so the chip's page must be at
least 64 bytes:

| Chip | Size | Page | |
|---|---|---|---|
| 24LC256 | 32 KB | 64 bytes | tested |
| 24LC128 | 16 KB | 64 bytes | should work, not tested |
| 24LC512 | 64 KB | 128 bytes | should work, not tested |
| 24LC64, 24LC32 | 8 KB, 4 KB | 32 bytes | **no**: page too small (and 4 KB is too small anyway) |
| 24LC16 and smaller | 2 KB or less | | **no**: one address byte, like the original chip |
| 24LC1025 | 128 KB | | **no**: uses pin 3 differently |

Other makes (AT24C256, CAT24C256 and so on) are usually the same as the 24LC part of the same
size, but check page size and pins in the data sheet. Whatever the size, the flasher's check and
two read-backs will report a chip that does not work before you unplug.

## What is on the original chip

No firmware: only the unit's identity. M-Audio's driver loads the real firmware over USB every time
the unit is plugged in. Read from one unit's original 24LC02B:

```
b0 63 07 01 10 01 00 ff aa aa aa aa aa aa aa aa    then ff up to byte 255
```

`b0` tells the AN2131 that only an ID follows; `63 07 01 10` is the USB ID 0763:1001 and `01 00`
the device version 0.01 (both low byte first). The rest is not used. A lost or broken original can be
replaced by a 24LC02B programmed with these bytes.

## Undo

Unplug, put the original chip back with the notch the same way. You then need M-Audio's driver again.
