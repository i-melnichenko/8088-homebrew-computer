# QNX 2.21 on the 8088 board

This experimental port uses the [revision-2 BIOS](../../firmware/8088-mainboard/README.md).
It requires a working PIC, PIT and **at least 512 KiB of contiguous RAM
starting at RAM0**. With less RAM the loader stops at `QNX needs 512K`.

## Build

Use an unmodified `qnx.img` from the 1993 **QNX 2.21 for AT and PS2**
[3.5-inch release](https://winworldpc.com/product/qnx/22). Supply your own
licensed copy. The [builder](../../firmware/8088-mainboard/scripts/make-qnx-image.py)
patches fixed offsets, so it only accepts the 1,474,560-byte raw image with SHA-256
`9855e70e5f3ada86ca01e1994890615da94e44bbde3612e4a7ed215811cb5591`.

Run host commands from the repository root. The offline build uses NASM,
make and Python 3.

```sh
make -C firmware/8088-mainboard bios qnx QNX_IMAGE=/absolute/path/to/qnx.img
```

Omit `QNX_IMAGE` if the original is at `firmware/8088-mainboard/disks/qnx221-original.img`.
The build leaves it intact and writes `bios.bin` and `qnx221.img` to
`firmware/8088-mainboard/build/`.

## Boot and log in

With the BIOS installed, choose either boot source.

**Smart IO** — Copy `qnx221.img` to the root of a [FAT32 microSD card](../../firmware/smart-io-module/README.md#microsd).
Select **Boot → microSD images → qnx221.img**. The TFT and paired keyboard
work without a host. Set the image's FAT read-only attribute to prevent writes.

**UART** — Build [boardctl](../../tools/boardctl/README.md) with Go and
substitute your serial port. Keep the terminal open. At 9600 baud, the
progress dots can continue for several minutes.

```sh
go -C tools/boardctl build -o boardctl ./cmd
tools/boardctl/boardctl -port /dev/cu.usbserial-XXXX terminal \
  --disk firmware/8088-mainboard/build/qnx221.img --disk-readonly --boot
```

At `Login:`, enter `qnx`. The board has no RTC, so `The system date is not defined`
is expected. At the `$` prompt, try `pwd` (expect `1:/user/qnx`), `ls /`, `tsk` or `sleep 1`.

## Save files

Smart IO writes directly to the image on the card. For writable UART sessions,
exit boardctl with Ctrl-C, reset the board and boot a working copy.

```sh
mkdir -p firmware/8088-mainboard/disks
cp -n firmware/8088-mainboard/build/qnx221.img firmware/8088-mainboard/disks/qnx221.img
tools/boardctl/boardctl -port /dev/cu.usbserial-XXXX terminal \
  --disk firmware/8088-mainboard/disks/qnx221.img --boot
```

`cp -n` preserves an existing copy in `disks/`, which survives `make clean`.
To check persistence, run `cp /config/sys.init saved`, wait for the prompt
and reboot the same image. After login, `cp saved` should print the startup script.

## Adapter and limits

The builder applies [io.asm](io.asm) patches to the loader and real-mode
`os.2.21pcat` kernel without moving filesystem data. Keep the patched pair
together. The other kernel, `os.2.21atp`, requires protected mode.

- The loader services UART during decompression. The scheduler defers task
  switches in ROM and runs [IRQ0 at 20 Hz](../../firmware/8088-mainboard/docs/bios-api.md#pcxt-interrupts).
  The port makes no hard real-time guarantees.
- `fsys` uses INT 13h for one floppy. `dev` writes text through INT 10h.
  The idle task polls INT 16h for ASCII input. CPU-bound tasks can delay
  keyboard and host polling. BIOS retains COM1.
- `/config/sys.init` starts the timer service and prints the login hint.

Testing covers one text console. Extended keys, full-screen controls, direct
video memory, formatting, hard disks and networking are outside that scope.

## Verification

UART login, `pwd` and `tsk` have been tested on hardware. With Docker installed, run
`make -C firmware/8088-mainboard test-qnx` with the same `QNX_IMAGE` setting.
The emulator checks UART boot (512 KiB), Smart IO boot (640 KiB), login,
shell commands, sleep and file persistence across reboot on an in-memory copy.
