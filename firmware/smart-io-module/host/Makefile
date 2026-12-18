# HOME8088 disk for Smart IO Rev 1.0.
NASM ?= nasm
MAIN := ../../8088-mainboard
OS := $(MAIN)/os/home8088
PROGRAMS := build/kbd.com build/kbd5.com build/ota.com build/ota5.com build/video.com

build/smart.img: build/boot.bin build/kernel.bin $(PROGRAMS) $(MAIN)/scripts/make-os-image.py Makefile
	python3 $(MAIN)/scripts/make-os-image.py $@ $(filter %.bin %.com,$^)

build:
	mkdir -p $@

build/boot.bin: $(OS)/boot.asm | build
	$(NASM) -f bin -o $@ $<

build/kernel.bin: $(OS)/kernel.asm | build
	$(NASM) -f bin -o $@ $<

build/%.com: %.asm port.inc | build
	$(NASM) -f bin -o $@ $<

build/%5.com: %.asm port.inc | build
	$(NASM) -f bin -DPORT=0xA0 -o $@ $<
