# Class-compliant firmware for the MIDISPORT 2x2

Unofficial, open-source firmware that turns the original Midiman/M-Audio MIDISPORT 2x2 (1999,
AN2131 chip) into a standard USB MIDI device, so the computer needs no driver. The firmware boots
from a larger EEPROM chip that replaces the original one. Without a computer the unit becomes a MIDI
merger and splitter: IN A and IN B are mixed and sent to both outputs (see the [manual](docs/manual.pdf)).

![The original chip and the 24LC256 that replaces it](docs/photos/chips.jpg)

Not made, endorsed or supported by M-Audio or inMusic. "MIDISPORT" is only used to say which
hardware this is for. **No warranty: opening and modifying your unit is at your own risk.**

**Status: beta.** It runs on three units. Please read "What was tested" first.

## What you get

- Two MIDI inputs and outputs on anything that supports USB MIDI devices, without a driver
- About 1.7 ms from computer to computer through two units and a MIDI cable
- Merger and splitter: on a USB charger, IN A + IN B go to both outputs ([manual](docs/manual.pdf))
- The breathing USB LED
- Reversible: put the original chip back and the unit is as it was

## Is my unit supported?

Only the **original 2x2**, with an AN2131 chip. It reports itself to the computer as `0763:1001`
(or `0763:1002` with M-Audio's driver). Not supported: the Anniversary Edition, 1x1, 4x4, 8x8,
Uno and keyboards. The tool refuses their USB IDs.

## The easy way: the web flasher

**[Download flasher.html](https://github.com/cold-inferno/Midisport-2x2-CoreMIDI-custom-Firmware/releases)** from the newest release. It is one file that works
offline in **Chrome or Edge** on a computer: open it, connect, flash. It sets the unit's name, serial
number and USB ID, saves backups, and refuses to flash when the chip is not modified.

1. Do the [modification](docs/hardware.md): a 24LC256 in the EEPROM socket, with one pin rewired.
2. Open `flasher.html`, click Connect and choose **AN2131 EZUSB Microcontroller** (the unit with
   its new, empty chip).
3. Choose a name, click Flash, then unplug the unit and plug it in again.

To build the page yourself: `make flasher` in `firmware/` gives `build/flasher.html`.
The rest of this page is the command-line way.

Tested in Chrome on macOS: a new unit flashed from an empty chip, and backup, reflashing and running
from memory on a modified one. Not tested on Windows or Linux. On Windows the unit may first need the WinUSB driver.

## Try it without opening the unit

You need a Mac with Python 3 and libusb (`brew install libusb`) and SDCC 4.6 (`brew install sdcc`).

```
cd firmware
make
python3 ../tools/midi2x2.py list
python3 ../tools/midi2x2.py try build/fw.bin
```

The unit should show up in Audio MIDI Setup as "MIDI 2x2". This runs from memory only: unplug the
unit and it is back to normal. First remove any other driver or loader for the unit.

## Make it permanent

1. Do the [modification](docs/hardware.md): a 24LC256 in the EEPROM socket, with one pin rewired.
2. Connect only that unit, then:

```
python3 ../tools/midi2x2.py detect --blank
python3 ../tools/midi2x2.py write --blank build/fw.bin
```

`--blank` is only needed for the first write. Afterwards unplug the unit and plug it in again.
If a write is interrupted, the unit shows up as blank: run it again with `--blank`.

Give each unit its own name and serial number:

```
make PRODUCT="MIDI 2x2 A" SERIAL=A001
```

## USB ID

Builds use `0763:1003`: M-Audio's vendor number, as on the unit itself, with a product number the
original firmware does not use, so M-Audio's driver leaves it alone. The firmware needs no driver
with any ID, but a computer may react to IDs it already knows:

| USB ID | What it is | Use it? |
|---|---|---|
| `0763:1003` | M-Audio's vendor number with a product number of this project; not known to be used by an M-Audio product, but their list is not public | **default** |
| `1209:0001` | test ID of [pid.codes](https://pid.codes) | for your own units only; never distribute images with it |
| `0763:1001` | original 2x2 with its original chip | blocked: M-Audio's driver would load the original firmware over it |
| `0763:1002` | original 2x2 after M-Audio's driver loaded its firmware | blocked |
| `0547:2131` | the AN2131's own ID with an empty EEPROM; shared by many devices | blocked |
| `0000`, `FFFF` | not valid as vendor or product number | blocked |
| anything else | probably another product's | only if you know it is free |

## What was tested

Everything on two units, on one Mac (M2, macOS 15); a third unit flashed from an empty chip with the
web flasher passed the loopback test.

| | |
|---|---|
| Notes and SysEx up to 10,000 bytes, both ports, all directions at once | every byte correct |
| Merger: two drum rolls, overload, SysEx, clock, song position | nothing broken |
| A computer taking over from the merger during traffic | nothing broken |
| Short Mac sleep (about 15 seconds) | fine |
| iPhone | recognised, not tested further |
| Windows, Linux, long sleep, MIDI arriving while the computer sleeps | **not tested** |
| Interrupted EEPROM write | simulated only |
| Web flasher, Chrome on macOS | empty chip to working unit; backup and reflash of a modified one |

## Known limits

- On macOS, notes on one port wait while a large SysEx goes out on the other. macOS sends them one
  after the other.
- The unit does not go into low power while the computer sleeps.
- When more MIDI comes in than fits through the merger, it drops whole messages (note-offs last).
- USB 1.1, full speed. The test suite only covers the MIDI logic and the tool, not the USB code.

## About the code

This firmware was written by an AI (Claude) at the direction of a human owner, who tested it on
real hardware. Automated tests, deliberate fault injection and several AI reviews were used; no human
firmware engineer has reviewed it. Corrections are welcome.

- `firmware/` the firmware; start with `main.c`
- `tests/` run with `make test`; `tests/hardware/` needs a unit and loopback cables
- `tools/midi2x2.py` builds, tries and flashes images
- `flasher/` the web flasher; `make test-flasher` tests it (needs Node)
- `docs/` [manual](docs/manual.pdf), [modification](docs/hardware.md)

## Licence

GNU General Public License, version 2 only; see [LICENSE](LICENSE). Based on
[ezusbmidi](https://sourceforge.net/projects/usb-midi-fw/), copyright 2001 Lars Doelle. Contains no
M-Audio code.
