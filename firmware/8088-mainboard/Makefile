NASM ?= nasm
GO ?= go
EMULATOR_IMAGE ?= 8088-mainboard-emulator
BIOS_VERSION ?= dev

BUILD_DIR := build
SOFTWARE_DIR := ../../software
PRIVATE_DIR ?= ../../private
ORIGINALS_DIR := $(PRIVATE_DIR)/originals
PROGRAMS_DIR := $(SOFTWARE_DIR)/home8088/programs
SMART_IO_DIR := $(PROGRAMS_DIR)/smart-io
HOME8088_APPS := $(addprefix $(BUILD_DIR)/,city.com timer.com terminal.com video.com)

.PHONY: all clean bios os serial serial-ports keyboard test test-images FORCE

all: bios os

bios: $(BUILD_DIR)/bios.bin

$(BUILD_DIR):
	mkdir -p $@

BIOS_INCLUDES := $(wildcard bios/*.inc bios/debugger/*.inc bios/video/*.inc bios/ui/*.inc bios/uart/*.inc bios/utils/*.inc bios/pc/*.inc)
# Rebuild this small ROM on each invocation so a changed CI version cannot
# leave an old image behind. Examples retain normal incremental builds.
FORCE:

FLASHER_INCLUDES := $(wildcard bios/programs/flasher/*.inc) bios/state.inc bios/uart/constants.inc bios/uart/framing.inc \
                    bios/video.inc bios/smart_link.inc bios/video/smart_text.inc bios/video/smart_flasher.inc bios/ui/rows.inc
$(BUILD_DIR)/flasher.bin: bios/programs/flasher/main.asm $(FLASHER_INCLUDES) lib/memory.inc lib/uart16550.inc FORCE | $(BUILD_DIR)
	$(NASM) -f bin -I lib/ -I bios/ -I bios/programs/flasher/ -o $@ $<

$(BUILD_DIR)/bios.bin: bios/main.asm $(BIOS_INCLUDES) $(BUILD_DIR)/flasher.bin lib/lcd.inc lib/memory.inc lib/uart16550.inc lib/bios_api.inc scripts/rom-size.awk FORCE | $(BUILD_DIR)
	$(NASM) -f bin -I lib/ -I bios/ -D 'BIOS_VERSION="$(BIOS_VERSION)"' -l $(BUILD_DIR)/bios.lst -o $@ $<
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
test-images: $(addprefix $(BUILD_DIR)/,qnx-io.bin msdos3-boot.bin smartio.com)
	$(MAKE) bios os

.PHONY: test-emulator
test-emulator:
	docker build --build-context software=$(SOFTWARE_DIR) --build-arg BIOS_VERSION=$(BIOS_VERSION) -f tests/Dockerfile -t $(EMULATOR_IMAGE) .

test: test-emulator
	docker run --rm $(EMULATOR_IMAGE)

# Capture the assembled ROM in Unicorn and use the same rasterizer as the display.
.PHONY: renders
ifeq ($(shell uname -s),Darwin)
renders: CXXFLAGS += -isysroot $(shell xcrun --sdk macosx --show-sdk-path)
endif
renders: test-emulator | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -std=c++17 -I../smart-io-module/src scripts/render-tft.cpp \
		$$(pkg-config --cflags --libs libpng) -o $(BUILD_DIR)/render-tft
	docker run --rm -e PYTHONPATH=tests $(EMULATOR_IMAGE) python scripts/capture-tft.py > $(BUILD_DIR)/ui-screens.bin
	$(BUILD_DIR)/render-tft $(addprefix ../../docs/renders/bios-,post.png drives.png diagnostics.png debugger.png update.png) < $(BUILD_DIR)/ui-screens.bin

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

$(BUILD_DIR)/video.com: $(SMART_IO_DIR)/video.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

# The full DOS disk uses the same sources as the standalone program floppies.
.PHONY: quickbasic test-quickbasic games digger pop zork test-dos-drives test-dos-games

HARD_DISK_MB ?= 32
MSDOS3_DISK ?= $(ORIGINALS_DIR)/msdos331/MSDOS331-1440K.json
MSDOS_BUILDER = python3 scripts/make-msdos-image.py --originals-dir "$(ORIGINALS_DIR)" --build-dir "$(BUILD_DIR)"
MSDOS3_MOUNTS = $(foreach disk,msdos331 hdd-331-all,-v "$(abspath $(BUILD_DIR)/$(disk).img):/work/firmware/8088-mainboard/build/$(disk).img:ro")
SMARTIO_DIR := $(SOFTWARE_DIR)/msdos3/programs/smartio
.PHONY: msdos3 msdos3-hdd msdos3-floppy test-msdos3
msdos3-hdd: MSDOS_DRIVE = --drive C
msdos3-floppy: MSDOS_DRIVE = --drive A
msdos3 msdos3-hdd msdos3-floppy: $(addprefix $(BUILD_DIR)/,msdos3-boot.bin doshello3.com smartio.com)
	$(MSDOS_BUILDER) --msdos3 "$(MSDOS3_DISK)" $(MSDOS_DRIVE) --hard-disk-mb "$(HARD_DISK_MB)"

$(BUILD_DIR)/msdos3-boot.bin: $(SOFTWARE_DIR)/msdos3/boot.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

$(BUILD_DIR)/smartio.com: $(SMARTIO_DIR)/main.asm $(wildcard $(SMARTIO_DIR)/*.inc) lib/bios_api.inc | $(BUILD_DIR)
	$(NASM) -f bin -I lib/ -I $(SMARTIO_DIR)/ -o $@ $<

test-msdos3: msdos3 test-emulator
	docker run --rm $(MSDOS3_MOUNTS) \
		-e PYTHONPATH=tests $(EMULATOR_IMAGE) python -m unittest -v test_msdos3 test_smartio

quickbasic: $(BUILD_DIR)/msdos3-boot.bin
	$(MSDOS_BUILDER) --quickbasic

games: digger pop zork

digger pop zork: $(BUILD_DIR)/msdos3-boot.bin
	$(MSDOS_BUILDER) --game $@

# The emulator writes to private copies of both disks in RAM.
test-quickbasic: msdos3-floppy quickbasic test-emulator
	docker run --rm $(foreach disk,msdos331 qb45,-v "$(abspath $(BUILD_DIR)/$(disk).img):/work/firmware/8088-mainboard/build/$(disk).img:ro") \
		$(EMULATOR_IMAGE) python -m unittest discover -s tests -p test_quickbasic.py -v

# A blank hard disk for the card. An existing one can hold data, keep it.
.PHONY: hard-disk
hard-disk: $(BUILD_DIR)/c.img
$(BUILD_DIR)/c.img: | $(BUILD_DIR)
	dd if=/dev/zero of=$@ bs=1048576 count=$(HARD_DISK_MB)

test-dos-drives: msdos3 test-emulator
	docker run --rm $(MSDOS3_MOUNTS) \
		$(EMULATOR_IMAGE) python -m unittest discover -s tests -v -k DOSDrivesTest -k HardDiskDOSTest

test-dos-games: msdos3-floppy games test-emulator
	docker run --rm $(foreach disk,msdos331 digger pop zork,-v "$(abspath $(BUILD_DIR)/$(disk).img):/work/firmware/8088-mainboard/build/$(disk).img:ro") \
		$(EMULATOR_IMAGE) python -m unittest discover -s tests -v -k DiggerTest -k PrinceTest -k ZorkTest

$(BUILD_DIR)/doshello3.com: $(SOFTWARE_DIR)/msdos3/programs/hello/main.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

# QNX is optional. Only the board adapter is built in the test container.
QNX_IMAGE ?= $(ORIGINALS_DIR)/qnx221/qnx221-original.img
.PHONY: qnx test-qnx
qnx: $(BUILD_DIR)/qnx-io.bin
	python3 scripts/make-qnx-image.py "$(QNX_IMAGE)" $< $(BUILD_DIR)/qnx221.img

$(BUILD_DIR)/qnx-io.bin: $(SOFTWARE_DIR)/qnx/io.asm | $(BUILD_DIR)
	$(NASM) -f bin -o $@ $<

test-qnx: qnx test-emulator
	docker run --rm -v "$(abspath $(BUILD_DIR)/qnx221.img):/work/firmware/8088-mainboard/build/qnx221.img:ro" $(EMULATOR_IMAGE) python -m unittest discover -s tests -p test_qnx.py -v
