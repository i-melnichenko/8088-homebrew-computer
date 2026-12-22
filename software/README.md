# Operating systems

Install NASM, make and Python 3. From `firmware/8088-mainboard`, run
`make bios` to build the shared ROM, then build an image for your OS.

| Operating system | Build | Disk image |
| --- | --- | --- |
| [HOME8088 OS](home8088/README.md) | `make os` | `build/home8088.img` |
| [Microsoft MS-DOS 2.0](msdos/README.md) | `make msdos` | `build/msdos20.img` |
| [QNX 2.21](qnx/README.md) (experimental) | `make qnx` | `build/qnx221.img` |

- **HOME8088** includes a native shell, CITY, TIMER, TERMINAL and the
  [Smart IO utilities](home8088/README.md#commands). The default build stays offline.
- **MS-DOS** includes the original Microsoft kernel and command interpreter,
  the board's OEM I/O layer, HELLO, DEBUG and [Zork I](msdos/zork/README.md).
  The build downloads pinned sources and needs a host C compiler for JWasm.
  Supply local files to include [Digger](msdos/digger/README.md).
- **QNX** needs at least 512 KiB of contiguous RAM. Place the
  [original 1993 floppy image](qnx/README.md#build) at `disks/qnx221-original.img`
  or set `QNX_IMAGE` to its absolute path.

HOME8088 and DOS use FAT12. Each has its own `programs/` directory and
application API. QNX keeps its native filesystem.

## Boot and storage

- **Boot → microSD images** writes directly to the image on the
  [Smart IO card](../firmware/smart-io-module/README.md#microsd).
  Set the file's FAT read-only attribute to protect it.
- **Boot → UART disk** works without Smart IO. To boot directly, run
  `boardctl terminal --disk IMAGE --boot`. Add `--disk-readonly` to prevent writes.

HOME8088 only reads its filesystem. For DOS and QNX, keep writable copies
in `disks/`. Git ignores this directory and `make clean` removes only `build/`.
