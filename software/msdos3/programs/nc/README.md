# Norton Commander 2.00

![Norton Commander on the emulated Smart IO display after copying HELLO.TXT from A to B](../../../../docs/renders/msdos-nc.png)

Place the English `NC.EXE` (97,634 bytes) in `private/originals/nc/` and
build the [system disk](../../README.md#build). The builder checks its SHA-256. The full HDD
requires NC. The floppy builds without it when the file is missing.

Run `NC` at `A>` or `C>`. Both panels open on that drive. After booting from C you can
also run it at `B>`, the left panel then opens on B.

| Key | Action |
| --- | --- |
| Tab | Switch panels |
| F3, F4, F5 | View, edit, copy |
| F9, R, D, B | Show drive B on the right |
| F9, **Options → Save setup** | Save the layout, needs a writable system disk |
| F10, Enter | Quit |

The [launcher](smart.asm) loads `NC.EXE` from its own drive, gives it a text page in RAM
and sends changed characters to the Smart IO display through the BIOS. It supports no mouse.
