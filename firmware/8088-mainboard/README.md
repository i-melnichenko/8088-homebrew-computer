# Revision-2 8088 mainboard firmware

ROM BIOS performs POST, provides hardware services, runs diagnostics, loads an
operating system and updates EEPROM. Applications are loaded and run by the OS.
There is no BIOS program registry, application upload command or resident-app menu.
The board supports HOME8088 OS and Microsoft MS-DOS 2.0 through the same BIOS.

## Build

Requirements: NASM, make, Python 3; Go for boardctl.

```sh
make bios os
```

`build/bios.bin` is the single 32-KiB image for the 28C256 at physical
F8000..FFFFF. `build/home8088.img` is the FAT12 floppy containing
HOME8088 OS, CITY, TIMER, TERMINAL and the Smart IO utilities.
HOME8088 only reads its filesystem; boardctl opens disk images
read/write unless `--disk-readonly` is supplied. See
[OS build, commands and memory layout](../../software/home8088/README.md).

To use Microsoft MS-DOS 2.0, build `make bios msdos` and boot
`build/msdos20.img`. This build also requires a host C compiler for JWasm.
Both operating systems work with either boot source.
See the [operating systems index](../../software/README.md) to choose an image.

### BIOS display selection

The standard build uses `BIOS_DISPLAY=auto`. One ROM works with either
display, both displays or only UART. For a fixed panel, run one of these
commands. Each produces `build/bios.bin`.

| Command | Display before OS boot |
| --- | --- |
| `make bios BIOS_DISPLAY=auto` | Start on LCD and switch to Smart IO when its video link answers |
| `make bios BIOS_DISPLAY=lcd` | Keep the LCD menu and use Smart IO for keyboard and SD |
| `make bios BIOS_DISPLAY=tft` | Reserve the menu for TFT and keep LCD in status mode even while waiting for Smart IO |

Display selection applies only to the ROM monitor. OS video is negotiated
again at boot. The independent RAM flasher keeps its LCD and UART interface.

## Source layout

- `bios/`: ROM BIOS, PC services, UART protocol, diagnostics and RAM flasher.
- `bios/ui/`: monitor display selection, LCD status and TFT rendering.
- `lib/`: shared hardware drivers, memory definitions and BIOS API constants.
- `../../software/home8088/`: native OS and its `programs/` applications.
- `../../software/msdos/`: Microsoft DOS OEM layer, `programs/hello/` and the `zork/` package.
- `scripts/`: general image-building tools and ROM size reporting.
- `tests/`: board emulator and firmware/OS integration tests.
- `docs/`: BIOS API documentation.
- `build/`: generated binaries, disk images and upstream caches.
- `disks/`: ignored writable working images, preserved by `make clean`.

See the [operating systems index](../../software/README.md) for build targets and images.

## Hardware and POST

- Intel 8088, 8086 instructions, 20-bit real-mode address space.
- Five optional, distinct 128-KiB SRAM chips at 00000..9FFFF. At least one is
  required; the monitor and flasher can use any working bank. OS boot requires RAM0.
- GM16C550/16550 at 3F8..3FF, 9600 baud, 8N1.
- Optional PIC 8259A at 20/21 and PIT 8254 at 40..43. POST checks presence and
  independently verifies timer IRQ0 and UART IRQ4. Failed checks select polling.
- Optional HD44780 LCD2004 at 80/81 with display JP1 bridged. The single BIOS
  always writes it with bounded delays. R/W is grounded, so presence is not read.

The PC timer uses divisor 65536: approximately 18.2065 Hz. IRQ0 is vector 08h,
IRQ4 is 0Ch. The timer updates the BDA clock and calls INT 1Ch; UART IRQ drains
bytes into a bounded ring. Framing, console requests and disk service remain
foreground work. Long-running code must call BIOS regularly. ISR hooks must
remain short and must not reenter cooperative transport processing.

## Monitor

The menu contains Boot, Memory check, IRQ test and Info. Use Up/Down
to select an item. On the TFT, the right pane shows help for that item.
The bottom row shows what Enter will do. **Open** leads to another menu
or a confirmation, **Test** starts the IRQ check and **Boot** starts a disk.
Highlight **Info** to see POST results and hardware status in the right pane.
On the 20×4 LCD, press Enter on **Info** and scroll the list with Up/Down.
In auto mode, **F2** switches between LCD and TFT while Smart IO video is
available. Switching from the LCD Info list to the TFT highlights **Info**
in the main menu. Other pages keep their selection. The manual LCD choice lasts
until another F2 or reset. Both the paired BLE keyboard and boardctl
keyboard events can send F2.

The [TFT menu and debugger](../../docs/renders/tft-bios-debugger.png)
use all 40 columns. The blue title fills the first row, the teal heading
follows directly below and shortcuts occupy the last row. Control 4Bh
adds two pixels above and below each blue or teal band’s 8×8 characters.
The extra height comes from unused rows above the shortcuts. Clear (46h)
restores the regular 40×30 grid for applications. Yellow keys
are available, gray keys are disabled.

The BIOS polls C0h during normal monitor work, including while the ESP32
starts. It checks F0h/4Bh and F5h/D5h. This detects a video-capable ESP32.
Neither panel has physical presence feedback. Use F2 if Smart IO is connected
without a TFT. On link loss, auto mode resumes the LCD menu and retries
discovery. UART commands and direct boot remain available throughout.

While TFT is primary, LCD shows the BIOS version, installed memory and
link status, diagnostic progress or errors. When booting from microSD,
the selected filename remains visible on LCD alongside the drive mode.

The [TFT diagnostic screens](../../docs/renders/tft-bios-diagnostics.png)
show the test state in the upper right.

- **Memory check** lists the installed banks and asks for confirmation.
  Enter starts a destructive test. Esc cancels before it starts or stops
  it while running. Stopping cannot recover overwritten data. The percentage
  covers ten passes over the installed banks. The current pass, pattern and
  16-byte block appear while testing. The result shows successful and failed
  byte checks and the first mismatch with its address, expected byte and
  actual byte.
- **IRQ test** checks eight timer interrupts from PIT channel 0 through
  PIC IRQ0 to the CPU, then restores the runtime. **PASS** and **TIMEOUT**
  show the received count. For **NOT RUN**, check the hardware rows in red.
  The target rate is the timer setting.

Esc returns to the menu. Info includes the same POST/runtime fields as UART
`boardctl info`, including tested RAM banks, PIC/PIT, timer and UART RX mode.

**Boot** opens a source menu. Both sources require RAM0 and a working IRQ0 timer.

- **UART disk** is selected first. It boots a boardctl mount and works with
  an empty Smart IO slot. The TFT shows the mount status in the right pane
  and offers **Enter Boot** once a disk is mounted. Pressing Enter without
  a mount still shows NO BOOT TARGET.
  The boardctl `--boot` option still boots directly.
- **microSD images** requests the root directory from Smart IO on C0h.
  Use Up/Down and Enter to boot an image as A: without boardctl.
  Writes update the selected image on the card. The LCD shows READ ONLY
  for a FAT read-only file or an older Smart IO firmware.
  Esc goes back. Missing media, timeouts and invalid boot signatures leave
  the monitor available. See [wiring and card preparation](../smart-io-module/README.md#microsd).

There is no automatic countdown.
The RAM test preserves live BIOS state and stack while probing reserved bytes.
UART tests stop when host heartbeats disappear.

```sh
# From tools/boardctl, after building its current binary:
./boardctl -port /dev/cu.usbserial-0001 info
./boardctl -port /dev/cu.usbserial-0001 ram
./boardctl -port /dev/cu.usbserial-0001 irq-test
./boardctl -port /dev/cu.usbserial-0001 ram-test
./boardctl -port /dev/cu.usbserial-0001 terminal \
  --disk ../../firmware/8088-mainboard/build/home8088.img --boot
```

The normal UART protocol is **2.0**, frame version byte 02h. Normal boardctl
commands require it. EEPROM operations negotiate the installed upgrade transport
separately, including framing version 1, so older installed BIOS can be updated.
See [boardctl](../../tools/boardctl/README.md) and the
[wire specification](../../docs/uart-protocol.md).

### Optional BLE keyboard and TFT

The standard `build/bios.bin` supports UART input with or without a
[Smart IO module](../smart-io-module/README.md). Reserve C0h for Smart IO
(JP2 / CS6) or leave it unused. The BIOS writes F0h there during discovery
and continues servicing UART even when the module never replies.

After pairing once, wake the keyboard on its saved BLE channel. Use Up/Down
arrows, Enter and Esc in the BIOS menu. To try **Boot → UART disk**, mount the image
with the terminal command above and omit `--boot`. Keep boardctl running for
the virtual floppy and console. HOME8088 and MS-DOS read keys via INT 16h.
Only pairing, diagnostics and OTA need the updated Smart IO utilities.

The standard ROM detects [D2 with JP3 or JP4](../../docs/smart-io-module.md#interrupt-request)
on the first idle keyboard reply. The **SMART KBD** field in **Info** reports `IRQ5` or
`IRQ6` after a successful interrupt test. Older firmware, open
jumpers or an unavailable IRQ0 timer keep the field at `POLLING`. The same
INT 16h calls work in either mode.

At disk boot the ROM checks for Smart IO video support again. A compatible ESP32
enables a 40×30 text page on the ILI9341, with 8×8 CP437 characters and
16 foreground and background colors.
INT 10h output reaches the TFT and UART. Without video support the UART
console remains 80×25. Direct B800h writes are unsupported.
The [mode 4 BIOS services](docs/bios-api.md#smart-io-graphics) enable
320×200 graphics in four colors on an updated Smart IO TFT.

To check the palette, run `make os` in this directory, boot
`build/home8088.img` via boardctl and type `RUN VIDEO`.
See [INT 10h](docs/bios-api.md) for mode, cursor and attribute services.

### F12 debugger

Update both BIOS and Smart IO, boot HOME8088 or MS-DOS on the 40×30 TFT
and press **F12** on the paired BLE keyboard. With [D4](../../docs/smart-io-module.md#f12-debugger)
fitted, a program can be interrupted even in a loop with IF clear. Without
D4 the request waits for a BIOS keyboard poll. The same builds support both
configurations. The BIOS menu, pairing utility and EEPROM updater do not
enable this feature.

F12 opens the CPU view. The program stays paused while you inspect memory.
Use **F8** for memory or **F9** for the stack, then **Esc** to return to
the registers. **F5** continues the program from either view.

| Key | Action |
| --- | --- |
| F5 | Restore the saved text, colors and cursor and continue execution |
| F7 | Execute one supported instruction and stop again |
| F6 / F8 / F9 / F10 | Inspect CS:IP, DS:SI, SS:SP or ES:DI respectively |
| Left / Right, Up / Down, PgUp / PgDn | Move by a byte, eight bytes or a page of 80 bytes |
| G | Edit the address above the dump. Type eight hex digits, e.g. `0040006C` for `0040:006C`. Backspace moves left, Enter accepts and Esc cancels |
| Esc in a memory view | Return to the CPU view without executing an instruction |
| Esc in the CPU view, then Enter | Restart the BIOS, discarding unsaved work. Esc again cancels |

The CPU view shows registers, flags as 0 or 1 and eight bytes at CS:IP.
Common instructions have a mnemonic. `DB` shows an undecoded byte and `??`
marks unmapped memory. Inspection is read-only. F7 is grayed out during a
blocking INT 16h wait, when TF already belongs to a program, and for
instructions outside the supported subset, including INT, IRET, HLT,
prefixes and port I/O. During a keyboard wait, the address shown is the
return address. F5 resumes the wait. See the [protocol and limits](docs/bios-api.md#smart-io-debugger).

## BIOS and OS boundary

[The BIOS API](docs/bios-api.md) supplies standard PC-style interrupts plus
LCD/timing/UART extensions. Before OS boot, data and stack live in the selected
working bank. Boot moves the live upper half-bank into the upper 32 KiB of
contiguous RAM and reduces INT 12h/BDA conventional memory accordingly. BIOS
services and IRQ handlers locate their data independently of application SS.

The OS accesses a virtual floppy through INT 13h and owns application memory
and stacks. The current BIOS is an incremental PC/XT implementation. HOME8088 loads native COM files; Microsoft DOS loads DOS COM/EXE
programs through its OEM I/O layer. The Microsoft DOS target is tested;
arbitrary PC software compatibility is not implied. There is no RTC, PC video
RAM or physical PC keyboard controller.

## EEPROM updater

`bios/programs/flasher/` contains the independent RAM updater embedded in ROM.
Entering it stops PIT/UART IRQs, masks PIC, clears host sharing and copies the
updater into working RAM. It uses polling and makes no calls into ROM while
writing EEPROM. The normal ROM monitor cannot program EEPROM directly.

Host writes verify the complete EEPROM with SHA-256 before optional Reset.
ROM write SW1 must permit writing. `bios-read` can save or compare a complete
32-KiB image. Do not run another serial client during an update.

## Verification

`make test` builds images and executes the real assembly in a Docker/Unicorn
emulator. Tests cover protocol 2.0 rejection of other frame versions, optional
RAM/chips, diagnostics, EEPROM transfer/readback/reset, BIOS calls on independent
stacks, PC clock services, boot sectors, FAT12, fragmented COM files and OS return.
Go tests cover the host transport, PTYs, cancellation and legacy EEPROM upgrades.
The Docker build excludes host `build/` and `disks/` directories and rebuilds
BIOS/HOME8088 images only. DOS game tests therefore skip in the default
`make test` run. To include both OSes and games, install the packages from
`tests/requirements.txt` in a local Python environment, then from the repository
root run:

```sh
make -C firmware/8088-mainboard bios os msdos BIOS_VERSION=dev-disk
BIOS_VERSION=dev-disk python3 -m unittest discover -s firmware/8088-mainboard/tests -v
```

Set the test `BIOS_VERSION` to the same label used for assembly.
Emulation checks behavior, not physical timing or wiring.

## Microsoft MS-DOS 2.0

`make msdos` builds an image with the pinned, unmodified Microsoft MS-DOS 2.00
kernel and COMMAND 2.02, plus a small OEM I/O layer using our PC BIOS services.
MS-DOS is a supported OS option with a UART console and a FAT12 disk.
boardctl mounts are writable by default; `--disk-readonly` protects the image.
The image includes HELLO, Microsoft DEBUG and [Zork I](../../software/msdos/zork/README.md)
with Infocom's DOS console interpreter. The game requires at least 256 KiB RAM.
The same build adapts local copies of [Digger](../../software/msdos/digger/README.md)
and [Prince of Persia 1.4](../../software/msdos/pop1_4/README.md)
for Smart IO modes 04h and 13h respectively.
See [build and run instructions](../../software/msdos/README.md). The DOS target
downloads verified Microsoft and Zork inputs into build output. The default build stays offline.
Use the updated `dev-disk` BIOS and boardctl for write support. The Microsoft
kernel and COMMAND.COM remain unmodified.
