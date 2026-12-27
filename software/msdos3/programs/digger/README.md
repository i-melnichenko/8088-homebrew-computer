# Digger

Place `DIGGER.COM` (57,412 bytes) and `DIGGER.TXT` in
`private/originals/digger/`, then
build the [system HDD](../../README.md#programs-on-c) or the
[program floppy](../../README.md#programs-on-b) `digger.img`. Start it with `DIGGER`.
It needs the Smart IO display and a BLE keyboard for held keys.

| Key | Action |
| --- | --- |
| Enter | Skip the Windmill message, start |
| Esc | One or two players |
| Arrows, F1 | Move, shoot |
| Space | Pause, any key resumes |
| F10 | Return to DOS |

There is no sound or joystick. High scores are saved in `DIGGER.SCO`.

**Do not run the original `DIGGER.COM` on a FAT disk.** It writes scores directly to
cylinder 39, head 0, sector 1.

## Adaptation

The builder checks the SHA-256 and applies [smart.asm](smart.asm) to a copy. The game draws
to a 16,000-byte page in RAM and sends changed rectangles in mode 04h through
[INT 10h/AH=81h](../../../../firmware/8088-mainboard/docs/bios-api.md#smart-io-graphics).
New sprite routines work on words. After ten seconds without a display the game exits.

The game moves by a fixed distance per step. `FRAME` sets eight steps per second, or
125 ms. A cycle model at 4.77 MHz gives 29 ms of work per step on average and 52 ms at
most. The game runs on the board, its frame rate there has not been measured.

[Emulator tests](../../../../firmware/8088-mainboard/tests/test_digger.py) cover play, a
lost link, scores and the sprite routines.
