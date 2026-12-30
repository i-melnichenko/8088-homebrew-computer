IMAGES ?= imelnichenko/8088-homebrew-computer
PLATFORMS ?= linux/amd64,linux/arm64
ASSEMBLER_IMAGE ?= $(IMAGES):8088-assembler-latest
DISK_BUILDER_IMAGE ?= $(IMAGES):8088-disk-builder-latest
EMULATOR_IMAGE ?= $(IMAGES):8088-mainboard-emulator-latest
GOLANG_IMAGE ?= $(IMAGES):golang-latest
PLATFORMIO_IMAGE ?= $(IMAGES):platformio-latest
KICAD_IMAGE ?= $(IMAGES):kicad-latest
BIOS_VERSION ?= dev

BIOS_DIR := firmware/8088-mainboard/bios
LIB_DIR := firmware/8088-mainboard/lib
HOME8088_DIR := software/home8088
MSDOS3_DIR := software/msdos3
SMARTIO_DIR := $(MSDOS3_DIR)/programs/smartio
# Keep the writable directories under the checkout for Docker bind mounts.
OUTPUT_ROOT ?= private
ifneq ($(abspath $(OUTPUT_ROOT)),$(CURDIR)/$(OUTPUT_ROOT))
$(error OUTPUT_ROOT must be a relative path below the repository root)
endif
BUILD_DIR := $(OUTPUT_ROOT)/build
PRIVATE_DIR ?= private
ORIGINALS_DIR := $(PRIVATE_DIR)/originals

.PHONY: all clean FORCE
all: bios os

$(BUILD_DIR):
	mkdir -p $@

clean:
	rm -rf -- "$(BUILD_DIR)" $(BOARDCTL) $(dir $(BOARDCTL_ALL)) bin/esptool

FORCE:

# Each directory in build/ is a tool in a Docker image. docker run downloads a missing
# one from Docker Hub. After a change in build/ make its image here, then publish it.
TOOLS := 8088-assembler 8088-disk-builder 8088-mainboard-emulator golang kicad platformio
.PHONY: images publish pull $(TOOLS:%=image-%) $(TOOLS:%=publish-%) $(TOOLS:%=pull-%)
images: $(TOOLS:%=image-%)
publish: $(TOOLS:%=publish-%)
pull: $(TOOLS:%=pull-%)

# arm64 for Apple Silicon, amd64 for PCs and GitHub Actions.
$(TOOLS:%=image-%): image-%:
	docker build --platform $(PLATFORMS) -t $(IMAGES):$*-latest build/$*

# Pushes what image-% has built, for all platforms. Needs docker login.
$(TOOLS:%=publish-%): publish-%: image-%
	docker push $(IMAGES):$*-latest

$(TOOLS:%=pull-%): pull-%:
	docker pull $(IMAGES):$*-latest

# Programs in bin/ run on this computer.
HOST_OS := $(shell uname -s | tr A-Z a-z)
HOST_ARCH := $(patsubst x86_64,amd64,$(patsubst aarch64,arm64,$(shell uname -m)))

# A tool sees the repository read only and writes to BUILD_DIR, programs go to bin.
DOCKER_RUN := docker run --rm --user $(shell id -u):$(shell id -g)
# Protect both sets of keys when reproducing a CI build in a local checkout.
OTHER_ROOTS := $(filter-out $(OUTPUT_ROOT),private .ci)
hide = $(foreach dir,$(wildcard $(1)),--tmpfs /work/$(dir):ro)
SOURCE_RUN = $(DOCKER_RUN) -v .:/work:ro \
	$(call hide,$(SMART_IO_DIR)/.ota $(SMART_IO_DIR)/.pio $(SMART_IO_DIR)/.boot-backup)
# Originals can lie outside the repository, then their path is absolute.
comma := ,
outside = $(if $(filter /%,$(1)),--mount type=bind$(comma)source="$(1)"$(comma)target="$(1)"$(comma)readonly)
BUILD_RUN = $(SOURCE_RUN) -v ./$(BUILD_DIR):/work/$(BUILD_DIR) \
	$(call hide,$(SMART_IO_KEYS) $(SMART_IO_BUILD) $(foreach root,$(OTHER_ROOTS),$(root)/smart-io $(root)/build/smart-io)) $(MOUNTS)
ASSEMBLE = $(BUILD_RUN) $(ASSEMBLER_IMAGE)
NASM = $(ASSEMBLE) nasm -f bin
BUILD_DISK = $(BUILD_RUN) $(DISK_BUILDER_IMAGE) python

.PHONY: bios
bios: $(BUILD_DIR)/bios.bin

# Assembled on each invocation, so that a changed BIOS_VERSION cannot leave an old ROM behind.
$(BUILD_DIR)/flasher.bin: $(BIOS_DIR)/programs/flasher/main.asm FORCE | $(BUILD_DIR)
	$(NASM) -I $(LIB_DIR)/ -I $(BIOS_DIR)/ -I $(<D)/ -o $@ $<

$(BUILD_DIR)/bios.bin: $(BIOS_DIR)/main.asm $(BUILD_DIR)/flasher.bin FORCE | $(BUILD_DIR)
	$(NASM) -I $(LIB_DIR)/ -I $(BIOS_DIR)/ -I $(BUILD_DIR)/ -D 'BIOS_VERSION="$(BIOS_VERSION)"' -l $(BUILD_DIR)/bios.lst -o $@ $<
	@$(ASSEMBLE) awk -v image_size="$$(wc -c < $@)" -f /scripts/rom-size.awk $(BUILD_DIR)/bios.lst

# ESP32-S3 of the Smart I/O Module. The firmware contains the keys and the Wi-Fi network
# from SMART_IO_KEYS, make clean does not touch them.
SMART_IO_DIR := firmware/smart-io-module
SMART_IO_KEYS := $(OUTPUT_ROOT)/smart-io
SMART_IO_BUILD := $(BUILD_DIR)/smart-io
SMART_IO_HOST ?= smart-io.local
# Docker does not inherit the host umask. Protect new files inside the container too.
PLATFORMIO = $(DOCKER_RUN) -v ./$(SMART_IO_DIR)/src:/work/$(SMART_IO_DIR)/src:ro \
	-v ./$(SMART_IO_DIR)/platformio.ini:/work/$(SMART_IO_DIR)/platformio.ini:ro \
	-v ./$(SMART_IO_KEYS):/work/$(SMART_IO_KEYS) -v ./$(SMART_IO_BUILD):/work/$(SMART_IO_BUILD) \
	$(PLATFORMIO_IMAGE) sh -c 'umask 077; exec "$$@"' sh
SMART_IO_OTA = $(PLATFORMIO) python /scripts/smart-io-ota.py --keys $(SMART_IO_KEYS) --host $(SMART_IO_HOST)

.PHONY: smart-io-private smart-io smart-io-flash smart-io-ota smart-io-wifi smart-io-ap smart-io-status
# Also protect existing keys and cached objects from earlier builds.
smart-io-private:
	mkdir -p -m 700 $(SMART_IO_KEYS) $(SMART_IO_BUILD)
	chmod -R go-rwx $(SMART_IO_KEYS) $(SMART_IO_BUILD)

smart-io: | smart-io-private
	$(SMART_IO_OTA) prepare
	$(PLATFORMIO) env PLATFORMIO_SRC_DIR=/work/$(SMART_IO_DIR)/src PLATFORMIO_BUILD_DIR=/work/$(SMART_IO_BUILD)/build \
		PLATFORMIO_BUILD_FLAGS=-I/work/$(SMART_IO_KEYS) \
		pio run -d $(SMART_IO_BUILD) -c /work/$(SMART_IO_DIR)/platformio.ini
	$(PLATFORMIO) sh -c 'cp $$PLATFORMIO_CORE_DIR/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin $(SMART_IO_BUILD)/'

# USB, on the host. The rest of the flash with the saved settings stays.
bin/esptool: build/platformio/Dockerfile
	mkdir -p $(@D)
	$(DOCKER_RUN) -v ./$(@D):/work/$(@D) $(PLATFORMIO_IMAGE) cp /opt/esptool/$(HOST_OS)-$(HOST_ARCH)/esptool $@

ifdef SERIAL_PORT
smart-io-flash: smart-io bin/esptool
	bin/esptool --chip esp32s3 --port $(SERIAL_PORT) --baud 460800 write-flash \
		0x0 $(SMART_IO_BUILD)/build/n16r8/bootloader.bin 0x8000 $(SMART_IO_BUILD)/build/n16r8/partitions.bin \
		0xe000 $(SMART_IO_BUILD)/boot_app0.bin 0x10000 $(SMART_IO_BUILD)/build/n16r8/firmware.bin
else
smart-io-flash:
	$(error Set SERIAL_PORT, e.g. make smart-io-flash SERIAL_PORT=/dev/cu.usbmodemXXXX)
endif

# Wi-Fi, from the container.
smart-io-ota: smart-io
	$(SMART_IO_OTA) upload $(SMART_IO_BUILD)/build/n16r8/firmware.bin

smart-io-wifi: DOCKER_RUN += -it
smart-io-wifi smart-io-ap smart-io-status: smart-io-%: | smart-io-private
	$(SMART_IO_OTA) $*

# Boards. The project in hardware/<board>/ has the name of the folder.
BOARDS := 8088-mainboard display-module smart-io-module
KICAD = $(BUILD_RUN) $(KICAD_IMAGE)
.PHONY: gerbers check-boards netlists $(BOARDS:%=gerbers-%) $(BOARDS:%=check-%) $(BOARDS:%=netlist-%)
gerbers: $(BOARDS:%=gerbers-%)
check-boards: $(BOARDS:%=check-%)
netlists: $(BOARDS:%=netlist-%)

# The archive for the fabricator, $(BUILD_DIR)/gerbers/<board>.zip.
$(BOARDS:%=gerbers-%): gerbers-%: | $(BUILD_DIR)
	mkdir -p $(BUILD_DIR)/gerbers
	$(KICAD) sh build/kicad/scripts/gerbers.sh hardware/$*/$*.kicad_pcb $(BUILD_DIR)/gerbers/$*.zip

# ERC, DRC and the comparison of the schematic with the PCB.
$(BOARDS:%=check-%): check-%: | $(BUILD_DIR)
	mkdir -p $(BUILD_DIR)/checks
	$(KICAD) sh /scripts/check.sh hardware/$*/$* $(BUILD_DIR)/checks/$*

# Release tags must match the revision printed on the board.
.PHONY: $(BOARDS:%=check-revision-%)
$(BOARDS:%=check-revision-%): check-revision-%: | $(BUILD_DIR)
	$(KICAD) python3 build/kicad/scripts/check-revision.py hardware/$*/$*.kicad_pcb "$(REVISION)"

# Export the schematic netlist of each board as KiCad XML.
$(BOARDS:%=netlist-%): netlist-%: | $(BUILD_DIR)
	mkdir -p $(BUILD_DIR)/netlists
	$(KICAD) kicad-cli sch export netlist --format kicadxml --output $(BUILD_DIR)/netlists/$*.xml hardware/$*/$*.kicad_sch

# Built in Docker, but runs on the host, because only the host sees the serial port.
# boardctl is for this computer, boardctl-all for each platform of a release.
BOARDCTL := bin/boardctl
GO_RUN := $(DOCKER_RUN) -v ./tools/boardctl:/work/tools/boardctl:ro
BOARDCTL_ALL := $(patsubst %,bin/%/boardctl,darwin-arm64 darwin-amd64 linux-arm64 linux-amd64)
$(BOARDCTL): TARGET = $(HOST_OS) $(HOST_ARCH)
$(BOARDCTL_ALL): TARGET = $(subst -, ,$(notdir $(@D)))
$(BOARDCTL) $(BOARDCTL_ALL): tools/boardctl/go.mod $(wildcard tools/boardctl/cmd/*.go tools/boardctl/internal/*/*.go) build/golang/Dockerfile
	mkdir -p $(@D)
	$(GO_RUN) -v ./$(@D):/work/$(@D) -e GOOS=$(word 1,$(TARGET)) -e GOARCH=$(word 2,$(TARGET)) $(GOLANG_IMAGE) go -C tools/boardctl build -trimpath -o /work/$@ ./cmd

.PHONY: boardctl-all test-boardctl
boardctl-all: $(BOARDCTL_ALL)
test-boardctl:
	$(GO_RUN) $(GOLANG_IMAGE) go -C tools/boardctl test ./...

# Usage: make serial SERIAL_PORT=/dev/cu.usbserial-XXXX
# boardctl opens the device directly and does not create cu lock files.
.PHONY: boardctl serial serial-ports keyboard
boardctl serial keyboard: $(BOARDCTL)

serial:
ifndef SERIAL_PORT
	$(error Set SERIAL_PORT, e.g. make serial SERIAL_PORT=/dev/cu.usbserial-XXXX)
endif
	$(BOARDCTL) -port $(SERIAL_PORT) console

serial-ports:
	@ls -1 /dev/cu.* 2>/dev/null || true

keyboard:
ifndef SERIAL_PORT
	$(error Set SERIAL_PORT, e.g. make keyboard SERIAL_PORT=/dev/cu.usbserial-XXXX)
endif
	$(BOARDCTL) -port $(SERIAL_PORT) keyboard

# HOME8088 with its LCD and Smart I/O examples.
HOME8088_DISKS := $(BUILD_DIR)/home8088.img
.PHONY: os
os: $(BUILD_DIR)/home8088.img

$(BUILD_DIR)/os-boot.bin: $(HOME8088_DIR)/boot.asm
	$(NASM) -o $@ $<

$(BUILD_DIR)/os-kernel.bin: $(HOME8088_DIR)/kernel.asm
	$(NASM) -l $(BUILD_DIR)/os-kernel.lst -o $@ $<

$(BUILD_DIR)/video.com: $(HOME8088_DIR)/programs/smart-io/video.asm
	$(NASM) -o $@ $<

$(BUILD_DIR)/city.com: $(HOME8088_DIR)/programs/citylights/main.asm $(LIB_DIR)/bios_api.inc
	$(NASM) -I $(LIB_DIR)/ -o $@ $<

$(BUILD_DIR)/timer.com $(BUILD_DIR)/terminal.com: $(BUILD_DIR)/%.com: $(HOME8088_DIR)/programs/%/main.asm $(LIB_DIR)/bios_api.inc
	$(NASM) -I $(LIB_DIR)/ -o $@ $<

HOME8088_APPS := $(addprefix $(BUILD_DIR)/,city.com timer.com terminal.com video.com)
$(HOME8088_DISKS): $(BUILD_DIR)/os-boot.bin $(BUILD_DIR)/os-kernel.bin $(HOME8088_APPS) $(wildcard build/8088-disk-builder/scripts/*.py)
	$(BUILD_DISK) /scripts/make-home8088-image.py $@ $(filter %.bin %.com,$^)

# MS-DOS. The full hard disk uses the same programs as the floppies for B.
HARD_DISK_MB ?= 32
MSDOS3_DISK ?= $(ORIGINALS_DIR)/msdos331/MSDOS331-1440K.json
MSDOS_BUILDER = $(BUILD_DISK) build/8088-disk-builder/scripts/make-msdos-image.py --originals-dir "$(ORIGINALS_DIR)" --build-dir $(BUILD_DIR)
ZORK := $(BUILD_DIR)/zork-upstream/ZORK1.EXE
.PHONY: msdos3 msdos3-hdd msdos3-floppy quickbasic games digger pop zork
msdos3-hdd: MSDOS_DRIVE = --drive C
msdos3-floppy: MSDOS_DRIVE = --drive A
msdos3 msdos3-hdd msdos3-floppy: MOUNTS = $(call outside,$(ORIGINALS_DIR)) $(call outside,$(MSDOS3_DISK))
# Rev 1.x uses different QuickBASIC launchers for B: and C:.
DOS_PROGRAMS := $(MSDOS3_DIR)/programs
DOS_INCLUDES := $(wildcard $(DOS_PROGRAMS)/*.inc)
$(BUILD_DIR)/nc.com: $(DOS_PROGRAMS)/nc/smart.asm $(DOS_INCLUDES)
	$(NASM) -I $(DOS_PROGRAMS)/ -o $@ $<

$(BUILD_DIR)/qb.com $(BUILD_DIR)/qb-hdd.com: $(DOS_PROGRAMS)/quickbasic/smart.asm $(DOS_PROGRAMS)/quickbasic/smart-screen.inc $(DOS_INCLUDES)
	$(NASM) -I $(DOS_PROGRAMS)/ -D 'QB_HOME="$(if $(filter qb-hdd.com,$(@F)),C:\QB45,B:)"' -o $@ $<

msdos3 msdos3-hdd msdos3-floppy: $(BUILD_DIR)/nc.com
quickbasic: $(BUILD_DIR)/qb.com
msdos3 msdos3-hdd: $(BUILD_DIR)/qb-hdd.com $(BUILD_DIR)/digger.com $(BUILD_DIR)/prince.exe $(ZORK)
msdos3 msdos3-hdd msdos3-floppy: $(addprefix $(BUILD_DIR)/,msdos3-boot.bin doshello3.com smartio.com)
	$(MSDOS_BUILDER) --msdos3 "$(MSDOS3_DISK)" $(MSDOS_DRIVE) --hard-disk-mb "$(HARD_DISK_MB)"

games: digger pop zork
digger: $(BUILD_DIR)/digger.com
pop: $(BUILD_DIR)/prince.exe
zork: $(ZORK)
quickbasic digger pop: MOUNTS = $(call outside,$(ORIGINALS_DIR))
digger pop zork: $(BUILD_DIR)/msdos3-boot.bin
	$(MSDOS_BUILDER) --game $@
quickbasic: $(BUILD_DIR)/msdos3-boot.bin
	$(MSDOS_BUILDER) --quickbasic

$(BUILD_DIR)/msdos3-boot.bin: $(MSDOS3_DIR)/boot.asm
	$(NASM) -o $@ $<

$(BUILD_DIR)/doshello3.com: $(MSDOS3_DIR)/programs/hello/main.asm
	$(NASM) -o $@ $<

$(BUILD_DIR)/smartio.com: $(SMARTIO_DIR)/main.asm $(wildcard $(SMARTIO_DIR)/*.inc) $(LIB_DIR)/bios_api.inc
	$(NASM) -I $(LIB_DIR)/ -I $(SMARTIO_DIR)/ -o $@ $<

# The adapters include the original program. The disk builder checks its SHA-256.
$(BUILD_DIR)/digger.com $(BUILD_DIR)/prince.exe: MOUNTS = $(call outside,$(ORIGINALS_DIR))
$(BUILD_DIR)/digger.com: $(MSDOS3_DIR)/programs/digger/smart.asm FORCE
	$(NASM) -D 'ORIGINAL="$(ORIGINALS_DIR)/digger/DIGGER.COM"' -o $@ $<
$(BUILD_DIR)/prince.exe: $(MSDOS3_DIR)/programs/pop/smart.asm FORCE
	$(NASM) -I $(<D)/ -D 'ORIGINAL="$(ORIGINALS_DIR)/pop/PRINCE.EXE"' -o $@ $<

$(ZORK): $(addprefix $(MSDOS3_DIR)/programs/zork/,build.py upstream.json)
	$(ASSEMBLE) python $< $(@D)

# QNX is optional. Only the board adapter is part of make test.
QNX_IMAGE ?= $(ORIGINALS_DIR)/qnx221/qnx221-original.img
.PHONY: qnx
qnx: MOUNTS = $(call outside,$(QNX_IMAGE))
qnx: $(BUILD_DIR)/qnx-io.bin
	$(BUILD_DISK) /scripts/make-qnx-image.py "$(QNX_IMAGE)" $< $(BUILD_DIR)/qnx221.img

$(BUILD_DIR)/qnx-io.bin: software/qnx/io.asm
	$(NASM) -o $@ $<

# A new assembler assembles everything again.
$(addprefix $(BUILD_DIR)/,os-boot.bin os-kernel.bin city.com timer.com terminal.com video.com msdos3-boot.bin \
	doshello3.com smartio.com nc.com qb.com qb-hdd.com digger.com prince.exe qnx-io.bin) $(ZORK): build/8088-assembler/Dockerfile | $(BUILD_DIR)

# A blank hard disk for the card. An existing one can hold data, keep it.
.PHONY: hard-disk
hard-disk: $(BUILD_DIR)/c.img
$(BUILD_DIR)/c.img: | $(BUILD_DIR)
	dd if=/dev/zero of=$@ bs=1048576 count=$(HARD_DISK_MB)

# The tests see only these build files and the disks that a target names.
TEST_FILES := $(addprefix $(BUILD_DIR)/,bios.bin flasher.bin os-boot.bin os-kernel.bin msdos3-boot.bin qnx-io.bin) $(HOME8088_DISKS)
EMULATE = $(SOURCE_RUN) --tmpfs /work/$(OUTPUT_ROOT) $(call hide,$(OTHER_ROOTS)) \
	-e PYTHONPATH=test -e BIOS_VERSION=$(BIOS_VERSION) -e BUILD_DIR=$(BUILD_DIR) \
	$(foreach file,$(TEST_FILES) $(DISKS:%=$(BUILD_DIR)/%.img),-v ./$(file):/work/$(file):ro) $(EMULATOR_IMAGE)
TESTS := test test-msdos3 test-quickbasic test-dos-drives test-dos-games test-qnx
.PHONY: $(TESTS)
$(TESTS): $(TEST_FILES)

test:
	$(EMULATE)

test-msdos3 test-dos-drives: DISKS = msdos331 hdd-331-all
test-msdos3: msdos3
	$(EMULATE) python -m unittest -v test_msdos3 test_smartio
test-dos-drives: msdos3
	$(EMULATE) python -m unittest discover -s test -v -k DOSDrivesTest -k HardDiskDOSTest

# The emulator writes to private copies of both disks in RAM.
test-quickbasic: DISKS = msdos331 qb45
test-quickbasic: msdos3-floppy quickbasic
	$(EMULATE) python -m unittest -v test_quickbasic

test-dos-games: DISKS = msdos331 digger pop zork
test-dos-games: msdos3-floppy games
	$(EMULATE) python -m unittest discover -s test -v -k DiggerTest -k PrinceTest -k ZorkTest

test-qnx: DISKS = qnx221
test-qnx: qnx
	$(EMULATE) python -m unittest -v test_qnx

.PHONY: test-smart-io
test-smart-io: | $(BUILD_DIR)
	$(BUILD_RUN) $(EMULATOR_IMAGE) cmake -S test/smart-io-module -B $(BUILD_DIR)/smart-io-tests -G Ninja \
		-DFIRMWARE_DIR=/work/$(SMART_IO_DIR)/src
	$(BUILD_RUN) $(EMULATOR_IMAGE) cmake --build $(BUILD_DIR)/smart-io-tests
	$(BUILD_RUN) $(EMULATOR_IMAGE) ctest --test-dir $(BUILD_DIR)/smart-io-tests --output-on-failure -j

# Replay BIOS frames through the Smart I/O TFT renderer.
.PHONY: renders
ifeq ($(shell uname -s),Darwin)
renders: CXXFLAGS += -isysroot $(shell xcrun --sdk macosx --show-sdk-path)
endif
renders: $(TEST_FILES)
	$(CXX) $(CXXFLAGS) -std=c++17 -Ifirmware/smart-io-module/src build/8088-mainboard-emulator/scripts/render-tft.cpp \
		$$(pkg-config --cflags --libs libpng) -o $(BUILD_DIR)/render-tft
	$(EMULATE) python build/8088-mainboard-emulator/scripts/capture-tft.py > $(BUILD_DIR)/ui-screens.bin
	$(BUILD_DIR)/render-tft $(addprefix docs/renders/bios-,post.png drives.png diagnostics.png debugger.png update.png) < $(BUILD_DIR)/ui-screens.bin
