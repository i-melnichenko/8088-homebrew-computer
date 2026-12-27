# Norton Commander 2.00

![Norton Commander on the emulated Smart IO TFT after copying HELLO.TXT from A to B](../../../../docs/renders/msdos-nc.png)

Place the English `NC.EXE` (97,634 bytes) in `private/originals/nc/` and
build the [system disk](../../README.md#build). The builder checks its SHA-256. The full HDD
requires NC. The floppy builds without it when the file is missing.

Run `NC` at `A>` or `C>`. The launcher loads `\NC.EXE` from the drive containing
`NC.COM` and provides the display adapter for the Smart IO TFT. After booting
from C, you can also enter `NC` at `B>`. With the supplied setup, the left panel
opens on B and the right panel on C.

| Key | Action |
| --- | --- |
| Tab | Switch panels |
| F3, F4, F5 | View, edit, copy |
| F9, R, D, B | Show drive B on the right |
| F9, **Options → Save setup** | Save the layout, needs a writable system disk |
| F10, Enter | Quit |

The [launcher](smart.asm) gives NC a text page in RAM and sends changed characters through
the BIOS. It supports no mouse.
