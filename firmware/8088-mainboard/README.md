# Mainboard firmware

32 KiB ROM BIOS for the revision-2 board: POST, PC/XT services, disk boot, diagnostics,
F12 debugger and EEPROM updater. Interfaces: [BIOS API](docs/bios-api.md),
[UART protocol](../../docs/uart-protocol.md).

## Build

Requires NASM, make and Python 3, for boardctl also Go.

| Target | Result in `build/` |
| --- | --- |
| `make bios` | `bios.bin` for the 28C256 at F8000..FFFFF. `BIOS_VERSION=...` sets the label |
| `make os` | `home8088.img` |
| `make msdos3-hdd` | `hdd-331-all.img`, [MS-DOS 3.31 and all programs on C](../../software/msdos3/README.md#hard-disk-c), 32 MB by default (`HARD_DISK_MB=5` to `256`) |
| `make msdos3-floppy` | `msdos331.img`, [MS-DOS 3.31 on A](../../software/msdos3/README.md#boot) |
| `make msdos3` | Both system images |
| `make quickbasic`, `digger`, `pop`, `zork`, `games`, `qnx` | [DOS programs for B](../../software/msdos3/README.md#programs-on-b) and [QNX](../../software/qnx/README.md) images |
| `make hard-disk` | `c.img`, a blank [hard disk](../smart-io-module/README.md#hard-disk-c) of `HARD_DISK_MB=32`, created only if missing |
| `make test`, `test-*`, `renders` | See [Verification](#verification) |

`make clean` removes `build/`. Keep writable images in `private/disks/` at the repository
root. See [Private files](../../software/README.md#private-files) for originals and backups.

## Hardware

| Part | Requirement |
| --- | --- |
| RAM | One to five consecutive 128 KiB chips starting at RAM0. See the [memory requirements for each OS](../../software/README.md) |
| UART | 16550 at 3F8..3FF, 9600 8N1 |
| PIC, PIT | 20/21 and 40..43. Required for disk boot, otherwise the monitor polls |
| [Smart IO](../../docs/smart-io-module.md) | Optional, C0h. Keep the port free without it |
| [LCD](../../docs/display-module.md) | Optional 20×4 HD44780, 80h/81h |

One ROM covers all combinations. Without a display use `boardctl` over UART, the menu
is not sent there.

## Power-on self test

![POST with 640 KiB, 128 KiB, a gap in RAM and a stopped timer](../../docs/renders/bios-post.png)

| Result | Meaning |
| --- | --- |
| `OK` | Passed |
| `EMPTY` | No working RAM detected beyond the last responding bank. These sockets can stay empty |
| `FAIL/ABSENT` | No valid response |
| `SKIP` | A responding RAM bank after a gap, or a check without its prerequisite |
| `STOPPED` | The PIT responds but does not count |
| `FAIL` | The IRQ test failed. Without IRQ4 the UART is polled, without IRQ0 disk boot is unavailable |

POST probes all five sockets with sample patterns. The full RAM test is in the menu.
If RAM0 fails, the board prints `RAM0 REQUIRED - HALTED` over UART and stops.
If a bank responds after a gap, disk boot is blocked. Setup and diagnostics remain
available using the consecutive banks below the gap.

POST waits for a key, including after a restart from Setup. **F2** or **Del** opens
BIOS Setup. Any other key starts the disk if RAM is consecutive from RAM0 and both
IRQ tests passed. A single 128 KiB chip in RAM0 is enough to start HOME8088.
A failed POST keeps the results on screen and still accepts **F2** and **Del**.

The BIOS starts the microSD image in A. Only an empty A lets it start
[hard disk C](../smart-io-module/README.md#hard-disk-c). A missing or invalid image
opens Setup on the affected drive. B and UART are never fallback targets.

At boot, `No disk inserted` means both A and C are empty. If the drive query
times out or the reply fails its CRC check, Setup shows `Smart IO not ready`.
Select a drive and press **Enter** to read the drive settings again.

## BIOS Setup

Up and Down select an item. The bottom row shows what Enter and Esc do.
Each drive change is saved immediately. **Esc** on the main screen opens the same
confirmation as **Exit & restart**. **Cancel** returns to Setup and keeps the changes.

![BIOS Setup, drive pages and restart confirmation](../../docs/renders/bios-drives.png)

| Item | Function |
| --- | --- |
| **Drive A**, **Drive B**, **Drive C** | **Select image**, **Access mode** (read only or read/write), **Eject**. [Card setup](../smart-io-module/README.md#microsd) |
| **Diagnostics** | **Memory test**, **IRQ test** |
| **Info** | Version, RAM, PIC/PIT, UART and keyboard mode (`IRQ1`, `IRQ5`, `IRQ6` or `Polling`) |
| **Exit & restart** | Choose **Restart** to run POST and wait for a key. **Cancel** is selected by default |

With a saved network the ESP32 provides [UTC date and time](docs/bios-api.md#int-1ah--clock)
at boot. On MS-DOS, [SMARTIO](../../software/msdos3/README.md#smart-io-utility) changes
floppies, creates images and manages Wi-Fi, the clock and module updates.

### Diagnostics

![Diagnostic screens](../../docs/renders/bios-diagnostics.png)

- **Memory test** erases RAM. Ten passes write and verify five patterns. In the map a
  cell is 16 KiB: blue is written, green verified, a red `█!█` marks an error. The
  result shows the first bad address with the read and the expected byte. Esc stops it.
- **IRQ test** counts eight PIT interrupts. For **NOT RUN** check the rows in red.

`boardctl ram-test`, `irq-test` and `info` do the same over UART.

### LCD

The LCD shows BIOS version, RAM, Smart IO and UART status, then test progress, boot
errors and disk status. The menu is only on the TFT.

## F12 debugger

Press **F12** on the BLE keyboard while HOME8088 or MS-DOS runs.

![Debugger](../../docs/renders/bios-debugger.png)

| Key | Action |
| --- | --- |
| F5 | Continue the program and restore its screen |
| F7 | Execute one instruction |
| F6, F8, F9, F10 | Show memory at CS:IP, DS:SI, SS:SP, ES:DI |
| Arrows, PgUp, PgDn | Move by a byte, 8 bytes or 80 bytes |
| G | Go to an address, eight hex digits |
| Esc | Return to the registers. From there: restart the BIOS, after a question |

- [D4](../../docs/smart-io-module.md#f12-debugger) is needed to stop a program that does
  not call the BIOS keyboard service.
- Memory is read-only. `??` is unmapped, `DB` an undecoded byte.
- F7 is unavailable during a keyboard wait, when the program uses TF, and for INT, IRET,
  HLT, prefixes and port I/O.

## EEPROM updater

[`boardctl bios-write`](../../tools/boardctl/README.md#eeprom-update) starts it. It runs
from RAM with polling and makes no ROM calls.

![BIOS update page](../../docs/renders/bios-update.png)

A cell is 1 KiB: blue is written, green read back, a red `!` failed. The host verifies
the image, so check the result in `boardctl` before a restart.

## Source layout

| Path | Content |
| --- | --- |
| `bios/main.asm` | ROM entry, selects the debugger driver |
| `bios/pc/` | INT 10h, 13h, 19h and 1Ah, UART and microSD disk drivers |
| `bios/uart/` | UART protocol commands |
| `bios/ui/` | POST, menu, lists, diagnostics, LCD status |
| `bios/video.inc`, `bios/video/` | Video driver interface and the Smart IO driver |
| `bios/debugger.inc`, `bios/debugger/` | Debugger core and its Smart IO driver |
| `bios/smart_*.inc`, `bios/keyboard.inc` | Mailbox, BLE keyboard, key queue |
| `bios/programs/flasher/` | EEPROM updater |
| `lib/` | Hardware drivers, memory map, [SDK](docs/bios-api.md#sdk) |
| `scripts/`, `tests/` | Image builders, emulator and tests |

Another display needs its own driver behind `bios/video.inc` and, for F12, a
`debug_driver_*` implementation. [test_flasher.py](tests/test_flasher.py) and
[test_debugger.py](tests/test_debugger.py) contain examples without Smart IO.

## Verification

The tests run the assembled ROM in an emulator. They do not check wiring or timing.

| Command | Scope |
| --- | --- |
| `make test` | BIOS, HOME8088, DOS boot sectors and QNX adapter in Docker |
| `make test-msdos3`, `test-quickbasic`, `test-dos-drives`, `test-dos-games` | DOS and programs, needs the local files |
| `make test-qnx` | QNX boot, needs the local image |
| `go -C ../../tools/boardctl test ./...` | Host tool |
| `make renders` | Regenerates the BIOS screenshots. Needs Docker, a C++17 compiler, pkg-config and libpng |

Without Docker, install `tests/requirements.txt` and run from the repository root:

```sh
make -C firmware/8088-mainboard test-images msdos3 quickbasic games BIOS_VERSION=dev
BIOS_VERSION=dev python3 -m unittest discover -s firmware/8088-mainboard/tests -v
```
