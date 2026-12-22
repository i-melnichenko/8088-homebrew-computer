NASM ?= nasm
GO ?= go
EMULATOR_IMAGE ?= 8088-mainboard-emulator
BIOS_VERSION ?= dev
BIOS_DISPLAY ?= auto
ifeq ($(BIOS_DISPLAY),auto)
DISPLAY_FLAG := -DUI_AUTO
else ifeq ($(BIOS_DISPLAY),lcd)
DISPLAY_FLAG := -DUI_LCD_ONLY
else ifeq ($(BIOS_DISPLAY),tft)
DISPLAY_FLAG := -DUI_TFT_ONLY
else
$(error BIOS_DISPLAY must be auto, lcd or tft)
endif

BUILD_DIR := build
SOFTWARE_DIR := ../../software
PROGRAMS_DIR := $(SOFTWARE_DIR)/home8088/programs
SMART_IO_DIR := $(PROGRAMS_DIR)/smart-io
HOME8088_APPS := $(addprefix $(BUILD_DIR)/,city.com timer.com terminal.com kbd.com kbd5.com ota.com ota5.com video.com)

.PHONY: all clean bios os serial serial-ports keyboard test test-images FORCE

all: bios os

bios: $(BUILD_DIR)/bios.bin

$(BUILD_DIR):
	mkdir -p $@

BIOS_INCLUDES := $(wildcard bios/*.inc bios/ui/*.inc bios/uart/*.inc bios/utils/*.inc bios/pc/*.inc)
# Rebuild this small ROM on each invocation so a changed CI version cannot
# leave an old image behind. Examples retain normal incremental builds.
FORCE:

$(BUILD_DIR)/flasher.bin: bios/programs/flasher/main.asm bios/programs/flasher/read.inc bios/programs/flasher/write.inc bios/programs/flasher/range.inc bios/programs/flasher/screen.inc bios/state.inc bios/uart/constants.inc bios/uart/framing.inc lib/memory.inc lib/uart16550.inc FORCE | $(BUILD_DIR)
	$(NASM) -f bin -I lib/ -I bios/ -I bios/programs/flasher/ -o $@ $<

$(BUILD_DIR)/bios.bin: bios/main.asm $(BIOS_INCLUDES) $(BUILD_DIR)/flasher.bin lib/lcd.inc lib/memory.inc lib/uart16550.inc lib/bios_api.inc scripts/rom-size.awk FORCE | $(BUILD_DIR)
	$(NASM) -f bin -I lib/ -I bios/ $(DISPLAY_FLAG) -D 'BIOS_VERSION="$(BIOS_VERSION)"' -l $(BUILD_DIR)/bios.lst -o $@ $<
	@awk -v image_size="$$(wc -c < "$@")" -f scripts/rom-size.awk $(BUILD_DIR)/bios.lst

# Usage: make serial SERIAL_PORT=/dev/cu.usbserial-XXXX
# boardctl opens the device directly and does not create cu lock files.
serial:
ifndef SERIAL_PORT
	$(error Set SERIAL_PORT, e.g. make serial SERIAL_PORT=/dev/cu.usbserial-XXXX)
endif
	$(GO) -C ../../tools/boardctl run ./cmd -port $(SERIAL_PORT) console

serial-ports:
	@ls -1 /dev/cu.* 2>/dev/null || true

keyboard:
ifndef SERIAL_PORT
	$(error Set SERIAL_PORT, e.g. make keyboard SERIAL_PORT=/dev/cu.usbserial-XXXX)
endif
	$(GO) -C ../../tools/boardctl run ./cmd -port $(SERIAL_PORT) keyboard

# One ROM image serves boards with and without the optional LCD module.
test-images: $(BUILD_DIR)/qnx-io.bin
	$(MAKE) bios os

.PHONY: test-emulator
test-emulator:
	docker build --build-context software=$(SOFTWARE_DIR) --build-arg BIOS_VERSION=$(BIOS_VERSION) -f tests/Dockerfile -t $(EMULATOR_IMAGE) .

test: test-emulator
	docker run --rm $(EMULATOR_IMAGE)

clean:
	rm -rf $(BUILD_DIR)

.PHONY: os
os: $(BUILD_DIR)/home8088.img

$(BUILD_DIR)/os-boot.bin: $(SOFTWARE_DIR)/home8088/boot.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

$(BUILD_DIR)/os-kernel.bin: $(SOFTWARE_DIR)/home8088/kernel.asm | $(BUILD_DIR)
	$(NASM) -f bin -l $(BUILD_DIR)/os-kernel.lst -o $@ $<

$(BUILD_DIR)/%.com: $(PROGRAMS_DIR)/%/main.asm lib/bios_api.inc | $(BUILD_DIR)
	$(NASM) -f bin -I lib/ -o $@ $<

$(BUILD_DIR)/home8088.img: $(BUILD_DIR)/os-boot.bin $(BUILD_DIR)/os-kernel.bin $(HOME8088_APPS) scripts/make-os-image.py Makefile
	python3 scripts/make-os-image.py $@ $(filter %.bin %.com,$^)

$(BUILD_DIR)/city.com: $(PROGRAMS_DIR)/citylights/main.asm lib/bios_api.inc | $(BUILD_DIR)
	$(NASM) -f bin -I lib/ -o $@ $<

$(BUILD_DIR)/kbd.com $(BUILD_DIR)/ota.com $(BUILD_DIR)/video.com: $(BUILD_DIR)/%.com: $(SMART_IO_DIR)/%.asm $(SMART_IO_DIR)/port.inc | $(BUILD_DIR)
	$(NASM) -f bin -I $(SMART_IO_DIR)/ -o $@ $<

# CS5 variants use A0h instead of the default CS6 port at C0h.
$(BUILD_DIR)/kbd5.com $(BUILD_DIR)/ota5.com: $(BUILD_DIR)/%5.com: $(SMART_IO_DIR)/%.asm $(SMART_IO_DIR)/port.inc | $(BUILD_DIR)
	$(NASM) -f bin -I $(SMART_IO_DIR)/ -DPORT=0xA0 -o $@ $<

# DOS includes Zork I and adapts local Digger and Prince of Persia files.
# MSDOS_SOURCE_DIR overrides the Microsoft download.
.PHONY: msdos
msdos: $(BUILD_DIR)/msdos-boot.bin $(BUILD_DIR)/msdos-io.bin $(BUILD_DIR)/doshello.com
	python3 scripts/make-msdos-image.py $(if $(MSDOS_SOURCE_DIR),--source "$(MSDOS_SOURCE_DIR)",)

$(BUILD_DIR)/msdos-boot.bin: $(SOFTWARE_DIR)/msdos/boot.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

$(BUILD_DIR)/msdos-io.bin: $(SOFTWARE_DIR)/msdos/io.asm | $(BUILD_DIR)
	$(NASM) -f bin -l $(BUILD_DIR)/msdos-io.lst -o $@ $<

$(BUILD_DIR)/doshello.com: $(SOFTWARE_DIR)/msdos/programs/hello/main.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

# QNX is optional. Only the board adapter is built in the test container.
QNX_IMAGE ?= disks/qnx221-original.img
.PHONY: qnx test-qnx
qnx: $(BUILD_DIR)/qnx-io.bin
	python3 scripts/make-qnx-image.py "$(QNX_IMAGE)" $< $(BUILD_DIR)/qnx221.img

$(BUILD_DIR)/qnx-io.bin: $(SOFTWARE_DIR)/qnx/io.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

test-qnx: qnx test-emulator
	docker run --rm -v "$(abspath $(BUILD_DIR)/qnx221.img):/work/firmware/8088-mainboard/build/qnx221.img:ro" $(EMULATOR_IMAGE) python -m unittest discover -s tests -p test_qnx.py -v
