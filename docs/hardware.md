# The modification

The unit's firmware does not fit in the original 24LC02B (256 bytes). You replace it with a
24LC256, which has to answer at another address. That takes one bent pin and one wire.

**Keep the original chip.** Putting it back undoes everything.

## You need

- a 24LC256 in DIP-8 (`24LC256-I/P`); other sizes were not tested
- a soldering iron, a short piece of thin insulated wire, a multimeter

## Check your unit first

Unplug USB and all MIDI cables and open the unit. The big chip must say AN2131. The EEPROM must be
in a socket: note which way its notch points, then pull it straight up.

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

      insulated wire: pin 1 to pin 8
```

1. Bend pin 1 outward, once and gently, so it stays out of the socket.
2. Solder the wire from pin 1 to pin 8, high up, so pin 8 still fits the socket.
3. Measure on the chip: 1 to 8 connected, 4 to 8 **not** connected, 1 to 4 **not** connected.
4. Insert it with the notch the same way as the old chip. Pin 1 must touch nothing.
5. Plug in USB only. If anything gets warm or smells, unplug at once.

The pin has to stay bent and wired as long as this chip is used.

**Never join pins 1 and 8 of the socket itself** instead.

<!-- photos: chip with wire, chip in socket -->

Pin 1 high gives the chip address 001, where the AN2131 looks for large EEPROMs; at 000 it expects
a small one. With an empty chip the unit shows up as `0547:2131`, which is expected.
Continue with "Make it permanent" in the [README](../README.md).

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
