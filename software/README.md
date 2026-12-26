# Operating systems

Requires NASM, make and Python 3. Run the targets in `firmware/8088-mainboard`, images go
to its `build/` directory.

| System | Build | Image | Needs |
| --- | --- | --- | --- |
| [HOME8088](home8088/README.md) | `make os` | `home8088.img` | 128 KiB |
| [MS-DOS 3.31](msdos3/README.md) | `make msdos3` | `msdos331.img` | 640 KiB, local DOS disk |
| [QNX 2.21](qnx/README.md), experimental | `make qnx` | `qnx221.img` | 512 KiB, local QNX disk |

All use the same BIOS and need a working PIC and PIT. Boot from
[microSD](../firmware/smart-io-module/README.md#microsd) or with
[boardctl](../tools/boardctl/README.md#boot-a-disk-image) over UART. Only MS-DOS uses drive B.
