# SPDX-License-Identifier: GPL-2.0-only
# Identity of the unit you build for. Give each unit its own SERIAL.
# 0763:1003: the unit's own vendor number, a product number the original firmware does not use.
VID          ?= 0763
PID          ?= 1003
MANUFACTURER ?= DIY
PRODUCT      ?= MIDI 2x2
SERIAL       ?= 0001

# Test builds: make DEF=-DFORCE_MERGE (always merge) or DEF=-DSIM_ALONE (attach to USB after 12 s).
# They get their own name and no EEPROM image, so they cannot be flashed by mistake.
DEF ?=
B    = build
OUT  = $(B)/fw$(if $(DEF),-TEST$(subst -D,-,$(DEF)))
SDCC = sdcc -mmcs51 --model-small --opt-code-speed --code-size 0x1600 --xram-loc 0x1600 \
       --xram-size 0x540 --iram-size 256
CCT  = cc -O1 -g -fsanitize=address,undefined -Wall -I. -I$(B)
SRC  = main.c an2131.h midi.h merge.h usb_desc.h Makefile

all: image
fw: $(OUT).ihx
image: fw
	$(if $(DEF),$(error test builds must not be flashed))
	python3 ../tools/midi2x2.py pack $(OUT).ihx $(B)/fw.bin $(VID) $(PID)
release: test
	$(if $(filter 1209:0001,$(VID):$(PID)),$(error 1209:0001 must not be distributed: set VID and PID))
	$(MAKE) image
# The web flasher carries a build with placeholder IDs and names; the page fills in real ones.
flasher:
	$(MAKE) image B=$(B)/template DEF= VID=FFFF PID=FFFF MANUFACTURER=MMMMMMMMMMMMMMMM \
	  PRODUCT=PPPPPPPPPPPPPPPPPPPP SERIAL=SSSSSSSS
	python3 ../flasher/build.py $(B)/template/fw.bin $(B)/flasher.html
test-flasher: flasher
	node ../tests/test_flasher.js $(B)/flasher.html
$(B):
	mkdir -p $(B)
$(B)/identity.h: FORCE | $(B)
	python3 make_identity.py $(VID) $(PID) "$(MANUFACTURER)" "$(PRODUCT)" "$(SERIAL)" > $@ || { rm -f $@; exit 1; }
# always rebuilt: a build must never carry the identity of an earlier one
$(OUT).ihx: $(SRC) $(B)/identity.h FORCE
	$(SDCC) -I$(B) $(DEF) main.c -o $@
test: $(B)/identity.h
	$(CCT) ../tests/test_midi.c -o $(B)/test_midi && $(B)/test_midi
	$(CCT) ../tests/test_merge.c -o $(B)/test_merge && $(B)/test_merge
	python3 ../tests/test_tool.py
clean:
	rm -rf $(B)
FORCE:
.PHONY: all fw image release test flasher test-flasher clean FORCE
