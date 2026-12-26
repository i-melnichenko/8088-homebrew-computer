# Digger on MS-DOS 3.31 and Smart IO

With `DIGGER.IMG` in drive B, type `B:` at the DOS prompt, then `DIGGER`.
Press Enter at the Windmill message.
At the title screen, Esc toggles one or two players and Enter starts the
game. Use the arrow keys to move and F1 to shoot. Press Space to pause,
any key to resume and F10 to return to DOS. Use a BLE keyboard for held
directions and simultaneous firing. UART input supplies individual key presses.
The TFT shows the game. UART mirrors the initial text only.

## Build and boot

Copy the original `DIGGER.COM` and `DIGGER.TXT` into
`software/msdos3/programs/digger/original/` before building.

Use the 640 KiB board with a working PIC/PIT
and the Smart IO TFT at C0h. From the repository root run

```sh
make -C firmware/8088-mainboard bios msdos3 digger BIOS_VERSION=dev
(cd firmware/smart-io-module && pio run -e n16r8)
```

Install the [mainboard BIOS](../../../../firmware/8088-mainboard/README.md)
and [Smart IO firmware](../../../../firmware/smart-io-module/README.md).
Copy `msdos331.img` and `digger.img` from `firmware/8088-mainboard/build/`
to the FAT32 microSD root. In the BIOS menu select `MSDOS331.IMG` for
**Drive A** and `DIGGER.IMG` for **Drive B**. Choose **Read / write**
on B to keep high scores. Return to the main menu and choose **Boot**.
Back up the working game disk before replacing it.

## How this build works

The inputs are the locally supplied `DIGGER.COM` (57,412 bytes) and
`DIGGER.TXT`. The builder verifies the executable digest before running
[smart.asm](smart.asm). Other releases have different code offsets.
`make digger` uses only local files and requires both inputs.

The original 8088 game code and data run under MS-DOS.
NASM redirects the hardware-dependent operations in the **generated**
COM file. The input files stay intact. The game draws to a 16 KiB
CGA-layout page in conventional RAM. A second page tracks changes sent
to the TFT through [INT 10h](../../../../firmware/8088-mainboard/docs/bios-api.md#smart-io-graphics).
The keyboard uses INT 16h. BIOS retains its timer, IRQ vectors and INT 60h.
PC speaker sound, joystick and CRT positioning are disabled. The original
text instructions on disk describe those PC features.

High scores use a 512-byte DOS file named `DIGGER.SCO` in the current
directory. **Do not run the input COM directly on a FAT disk.** Its score
routines address cylinder 39, head 0, sector 1 without consulting FAT.

[Emulator tests](../../../../firmware/8088-mainboard/tests/test_digger.py)
exercise the microSD boot path, steering, firing, pause, DOS return and
score file I/O. Physical frame rate and BLE timing still need board testing.
