# Operating systems

Requires NASM, make and Python 3. Run the targets in `firmware/8088-mainboard`, images go
to its `build/` directory.

| System | Build | Image | Needs |
| --- | --- | --- | --- |
| [HOME8088](home8088/README.md) | `make os` | `home8088.img` | 128 KiB |
| [MS-DOS 3.31 on C](msdos3/README.md#hard-disk-c) | `make msdos3-hdd` | `hdd-331-all.img` | 640 KiB, DOS, program originals and a host C compiler |
| [MS-DOS 3.31 on A](msdos3/README.md#boot) | `make msdos3-floppy` | `msdos331.img` | 640 KiB, local DOS disk |
| [QNX 2.21](qnx/README.md), experimental | `make qnx` | `qnx221.img` | 512 KiB, local QNX disk |

`make msdos3` builds both DOS images. All use the same BIOS and need a working PIC and PIT. Boot from
[microSD](../firmware/smart-io-module/README.md#microsd) or with
[boardctl](../tools/boardctl/README.md#boot-a-disk-image) over UART. MS-DOS also supports B and [C](msdos3/README.md#hard-disk-c) on microSD.

## Private files

Git ignores `private/` at the repository root. Create only the directories you use.
HOME8088 and the standard emulator tests work without it.

| Software | Directory under `private/originals/` | Files to supply |
| --- | --- | --- |
| [MS-DOS 3.31](msdos3/README.md#build) | `msdos331/` | `MSDOS331-1440K.json` |
| [QNX 2.21](qnx/README.md#build) | `qnx221/` | `qnx221-original.img` |
| [Norton Commander 2.00](msdos3/programs/nc/README.md) | `nc/` | `NC.EXE` (optional for the floppy) |
| [QuickBASIC 4.5](msdos3/programs/quickbasic/README.md) | `quickbasic/` | 12 distribution files |
| [Digger](msdos3/programs/digger/README.md) | `digger/` | `DIGGER.COM`, `DIGGER.TXT` |
| [Prince of Persia 1.3](msdos3/programs/pop/README.md) | `pop/` | `PRINCE.EXE`, `*.DAT` |

The builders only read the originals. To keep them outside the checkout, pass
`PRIVATE_DIR=/absolute/path` to make, with `originals/` inside that directory.

Keep writable images in `private/disks/`. A rebuild can replace images in
`firmware/8088-mainboard/build/` and `make clean` removes that entire directory.

Store backups in `private/backups/sd/`, `private/backups/eeprom/` or
`private/backups/disks/`. Keep another copy of important files outside the checkout
because `git clean -fdx` also removes ignored files.
