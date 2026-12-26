# Microsoft MS-DOS 3.31

DOS for the revision-2 board with 640 KiB, on two drives with Smart IO or one over UART.

## Build

The [PCjs disk](https://www.pcjs.org/software/pcx86/sys/dos/microsoft/3.31/) of June 1989
is not part of this repository. Download it and build from the repository root:

```sh
mkdir -p firmware/8088-mainboard/disks
curl -fo firmware/8088-mainboard/disks/MSDOS331-1440K.json \
  https://diskettes.pcjs.org/pcx86/sys/dos/microsoft/3.31/MSDOS331-1440K.json
make -C firmware/8088-mainboard bios msdos3
```

`MSDOS3_DISK=/absolute/path` selects another JSON or raw 1.44 MB file. The
[builder](../../firmware/8088-mainboard/scripts/make-msdos-image.py) checks its SHA-256.
It leaves out seven tools for other computers (MCONFIG, PROTO.SYS, READPORT, SETCMOS,
SETPORT, SETSPD, SETUP) and adds a [boot sector](boot.asm), HELLO and, if
present, [Norton Commander](programs/nc/README.md).

| Image | Content |
| --- | --- |
| `build/msdos331.img` | System disk for A, replaced by each build |
| `build/data.img` | Blank disk for B, created only if missing |

## Boot

**microSD:** copy both images to the [card](../../firmware/smart-io-module/README.md#microsd),
select `MSDOS331.IMG` for **Drive A** (read only is enough) and `DATA.IMG` for **Drive B**,
then choose **Boot**.

**UART:** drive A only, from a working copy:

```sh
cp -n firmware/8088-mainboard/build/msdos331.img firmware/8088-mainboard/disks/
tools/boardctl/boardctl -port /dev/cu.usbserial-XXXX terminal \
  --disk firmware/8088-mainboard/disks/msdos331.img --boot
```

## Programs on B

Build with `make -C firmware/8088-mainboard TARGET`, copy the image to the card, select it
for **Drive B** and boot. Enter `B:`, then the command. Read/write access is needed to save.
A build replaces its image, so back up your files first.

| Program | Target | Image | Command |
| --- | --- | --- | --- |
| [Digger](programs/digger/README.md) | `digger` | `digger.img` | `DIGGER` |
| [Zork I](programs/zork/README.md) | `zork` | `zork.img` | `ZORK1` |

`make games` builds both games. All but Zork need local original files.

## Limits

| Program | Limit |
| --- | --- |
| `FORMAT` | Not supported by the BIOS. Copy `data.img` instead |
| `FDISK` | No hard disk |
| `MODE` | Writes to PC video RAM |
| `GWBASIC` | Text only. Ctrl+Break works at `INPUT`, not in a running program. |

Other programs that write to PC video RAM need an adapter. DOS leaves 556.8 KiB for
programs. The system files must keep their positions on the disk.

`make -C firmware/8088-mainboard test-msdos3` tests boot, disks, GW-BASIC and
Norton Commander in the emulator, `test-dos-games` the programs on B.
