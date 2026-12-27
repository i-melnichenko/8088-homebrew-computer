# Prince of Persia 1.3

Place `PRINCE.EXE` and the `.DAT` files of the DOS 1.3 release in
`private/originals/pop/`, then
build the [system HDD](../../README.md#programs-on-c) or the
[program floppy](../../README.md#programs-on-b) `pop.img`. It needs the Smart IO TFT and a
BLE keyboard for held keys.

| Command | Mode |
| --- | --- |
| `PRINCE` | VGA, 256 colors |
| `PRINCE CGA` | CGA, four colors, faster |

The first word of `CONFIG.DAT` sets the default: 5 for VGA, 1 for CGA. Other video
switches start VGA mode.

| Key | Action |
| --- | --- |
| Enter | Start level one during the intro |
| Arrows | Move, jump |
| Shift or F1 | Careful step, grab a ledge, pick up |
| F10 | Quit to DOS |

There is no sound. DOS reloads COMMAND.COM from its boot drive on exit.
When booting from C, both floppy drives can stay empty.

## Adaptation

The builder checks the SHA-256 of `PRINCE.EXE` and applies [smart.asm](smart.asm),
[vga.inc](vga.inc) and [cga.inc](cga.inc) to a copy. The game draws to a page in RAM.
Changed rectangles go to the TFT through
[INT 10h/AH=81h](../../../../firmware/8088-mainboard/docs/bios-api.md#smart-io-graphics),
without unchanged rows and, in VGA mode, columns at the edges. If the display is lost, the
game continues, resends the page after a reconnect and exits after ten seconds without one.

| | VGA | CGA |
| --- | --- | --- |
| Page and buffers | 64,768 bytes | 18,560 bytes |
| Sprite cache | 128 sprites in 48,496 bytes | None |

- VGA mode also needs 280 KiB for the heap of the game and does not start with less than
  255 KiB.
- The cache keeps sprites as runs of visible pixels, about 10 clocks per pixel instead of
  62. It uses the space of the sound drivers and free DOS memory. With less memory it is
  smaller and the game slower.
- Each level load prepares 48 sprites of the prince, which takes 1.2 seconds.

## Speed

The game is limited to 12 frames per second, 10 in fights. A cycle model at 4.77 MHz gives
for VGA:

| Scene | Frames per second |
| --- | --- |
| Standing | 12 |
| Running | almost 9 |
| Fight | more than 6 |

CGA frames take 13% less time in motion and 17% less in fights.

[Emulator tests](../../../../firmware/8088-mainboard/tests/test_prince.py) cover the first
part of level one, a lost link, exit and the drawing routines in both modes.
