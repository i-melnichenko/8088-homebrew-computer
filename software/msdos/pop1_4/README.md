# Prince of Persia 1.4 on Smart IO

At the DOS prompt type `PRINCE` and press Enter. Press Enter again
during the intro to start level one. Use the arrow keys to move and
jump. Hold either Shift key for actions such as careful steps, grabbing
a ledge and picking up items. F1 also supplies the action button. Use a
BLE keyboard for simultaneous holds. F10 requests the game's usual
Ctrl+Q exit to DOS.

## Build and boot

Copy the original DOS 1.4 files into `software/msdos/pop1_4/original/`
before building. Place `PRINCE.EXE` and the `.DAT` files directly in that folder.

Use the full 640 KiB board with a working PIC/PIT and Smart IO TFT at
C0h. Build from the repository root.

```sh
make -C firmware/8088-mainboard bios msdos BIOS_VERSION=dev-disk
(cd firmware/smart-io-module && pio run -e n16r8)
```

Install the [mainboard BIOS](../../../firmware/8088-mainboard/README.md)
and [ESP32 firmware](../../../firmware/smart-io-module/README.md) with
mode 13h support. Back up existing saves before updating the card.
Copy `firmware/8088-mainboard/build/msdos20.img` to the FAT32 microSD root
as `MSDOS20.IMG`. Boot that image from the microSD menu. It also contains
Zork I, Digger when supplied, HELLO and DEBUG.

## Hardware adaptation

The [image builder](../../../firmware/8088-mainboard/scripts/make-msdos-image.py)
checks the supplied executable's SHA-256 and uses [smart.asm](smart.asm)
to adapt a build copy. It checks that the MZ header, relocation words and
size remain intact. The original executable and game data stay unchanged.
The disk includes the VGA resources and a 26-byte SETUP.DAT with external
drivers disabled. The game runs silently. The PC speaker driver would
otherwise replace the timer interrupt handler.

The adapter allocates two 64,768-byte buffers from DOS before the game's
heap grows. The first replaces the A000h page and holds the RGB palette
after the last pixel. The second tracks bytes acknowledged by Smart IO.
The drawing routines compare the changed rows and send spans through
[INT 10h/AH=80h](../../../firmware/8088-mainboard/docs/bios-api.md#smart-io-graphics).
The ESP32 converts indexed pixels to RGB565 for the 320×240 TFT.
With [burst writes](../../../docs/smart-io-module.md#mode-13h-burst-writes)
the BIOS sends common color indices in one port write and compresses runs
of equal pixels. Upgrade both the BIOS and Smart IO to enable this path.
An existing image with the mode 13h adapter can stay on the card.

BIOS retains IRQ0 and the PIT. An INT 1Ch callback advances the game's
60 Hz counters from BIOS ticks. INT 16h supplies press events and held
directions. The game restores the previous callback on exit.

[The integration test](../../../firmware/8088-mainboard/tests/test_prince.py)
runs the DOS executable from the shared image on the board emulator,
follows the prince across the first ledge, exits and checks the interrupt
vectors and DOS shell. Later levels remain untested.

## Graphics timing

On a revision 2 board, a HOME8088 test replayed seven level-one running
updates through INT 10h/AH=80h. Each pass sent 446 spans containing 5,142
bytes. The original protocol used 12,068 port writes per pass and the
burst protocol used 4,435. Eight passes on the physical 8088 took 559
timer ticks with the original firmware and 254 after updating the BIOS
and Smart IO (30.7 s and 14.0 s at 18.2 Hz). The timer covered the span
calls and replay loop. Actual gameplay also includes simulation and
drawing into the DOS buffers, so these timings cannot predict game FPS.
