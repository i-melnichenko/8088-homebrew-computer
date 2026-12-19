# Digger on MS-DOS 2.0 and Smart IO

Type `DIGGER` at the DOS prompt. Press Enter at the Windmill message.
At the title screen, Esc toggles one or two players and Enter starts the
game. Use the arrow keys to move and F1 to shoot. Press Space to pause,
any key to resume and F10 to return to DOS. Use a BLE keyboard for held
directions and simultaneous firing. UART input supplies individual key presses.
The TFT shows the game. UART mirrors the initial text only.

## Build and boot

Copy the original `DIGGER.COM` and `DIGGER.TXT` into
`software/msdos/digger/original/` before building.

Use at least 256 KiB contiguous RAM starting at RAM0, a working PIC/PIT
and the Smart IO TFT at C0h. From the repository root run

```sh
make -C firmware/8088-mainboard bios msdos BIOS_VERSION=dev-disk
(cd firmware/smart-io-module && pio run -e n16r8)
```

Install the [mainboard BIOS](../../../firmware/8088-mainboard/README.md)
and [Smart IO firmware](../../../firmware/smart-io-module/README.md).
Back up any existing saves before updating the card. Copy the shared
`firmware/8088-mainboard/build/msdos20.img` to the FAT32 microSD root as
`MSDOS20.IMG`. Select **Boot → microSD images → MSDOS20.IMG**.
A working copy mounted through boardctl also works. Use a writable
copy for high scores.

## How this build works

The inputs are the locally supplied `DIGGER.COM` (57,412 bytes) and
`DIGGER.TXT`. The builder verifies the executable digest before running
[smart.asm](smart.asm). Other releases have different code offsets.
Omitting the input executable leaves Digger out of the image. No download
is performed for this game.

The original 8088 game code and data run under the Microsoft kernel.
NASM redirects the hardware-dependent operations in the **generated**
COM file. The input files stay intact. The game draws to a 16 KiB
CGA-layout page in conventional RAM. A second page tracks changes sent
to the TFT through [INT 10h](../../../firmware/8088-mainboard/docs/bios-api.md#smart-io-graphics).
The keyboard uses INT 16h. BIOS retains its timer, IRQ vectors and INT 60h.
PC speaker sound, joystick and CRT positioning are disabled. The original
text instructions on disk describe those PC features.

High scores use a 512-byte DOS file named `DIGGER.SCO` in the current
directory. **Do not run the input COM directly on a FAT disk.** Its score
routines address cylinder 39, head 0, sector 1 without consulting FAT.

[Emulator tests](../../../firmware/8088-mainboard/tests/test_digger.py)
exercise the microSD boot path, steering, firing, pause, DOS return and
score file I/O. Physical frame rate and BLE timing still need board testing.
