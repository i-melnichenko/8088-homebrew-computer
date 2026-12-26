# Norton Commander 2.00

![Norton Commander on the emulated Smart IO TFT after copying HELLO.TXT from A to B](../../../../docs/renders/msdos-nc.png)

Place the English `NC.EXE` (97,634 bytes) in `software/msdos3/programs/nc/original/` and
build the [system disk](../../README.md#build). The builder checks its SHA-256 and skips
NC if the file is missing.

Start it with `NC` at `A>`, not with `NC.EXE`, which bypasses the display adapter. It needs
the Smart IO TFT.

| Key | Action |
| --- | --- |
| Tab | Switch panels |
| F3, F4, F5 | View, edit, copy |
| F9, R, D, B | Show drive B on the right |
| F9, **Options → Save setup** | Save the layout, needs a writable A |
| F10, Enter | Quit |

The [launcher](smart.asm) gives NC a text page in RAM and sends changed characters through
the BIOS. It supports no mouse.
