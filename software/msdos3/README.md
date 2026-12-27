# Microsoft MS-DOS 3.31

DOS for the revision-2 board with 640 KiB, on two floppy drives and a hard disk with Smart IO
or one drive over UART.

## Build

The [PCjs disk](https://www.pcjs.org/software/pcx86/sys/dos/microsoft/3.31/) of June 1989
is not part of this repository. Download it and build from the repository root:

```sh
mkdir -p private/originals/msdos331
curl -fo private/originals/msdos331/MSDOS331-1440K.json \
  https://diskettes.pcjs.org/pcx86/sys/dos/microsoft/3.31/MSDOS331-1440K.json
make -C firmware/8088-mainboard bios msdos3
```

`MSDOS3_DISK=/absolute/path` selects another JSON or raw 1.44 MB file. The
[builder](../../firmware/8088-mainboard/scripts/make-msdos-image.py) checks its SHA-256.
It leaves out seven tools for other computers (MCONFIG, PROTO.SYS, READPORT, SETCMOS,
SETPORT, SETSPD, SETUP) and adds a [boot sector](boot.asm), HELLO, SMARTIO and, if
present, [Norton Commander](programs/nc/README.md).

| Image | Content |
| --- | --- |
| `build/msdos331.img` | System disk for A, replaced by each build |
| `build/data.img` | Blank disk for B, created only if missing |

## Boot

You can also mount existing raw 360 KB and 720 KB images directly. Keep the
original size. Smart IO allows different formats in A and B, including a
1.44 MB system disk in A and a 360 KB data disk in B. For booting, the sector
at offset zero must end in `55 AA`. Data disks do not need that signature.

**microSD:** copy both images to the [card](../../firmware/smart-io-module/README.md#microsd),
press **F2** or **Del** during POST and select `MSDOS331.IMG` for **Drive A** (read only
is enough) and `DATA.IMG` for **Drive B**. Choose **Exit & restart → Restart**.
At the POST prompt, press Enter to boot from A.

**UART:** drive A only, from a working copy:

```sh
mkdir -p private/disks
cp -n firmware/8088-mainboard/build/msdos331.img private/disks/
tools/boardctl/boardctl -port /dev/cu.usbserial-XXXX terminal \
  --disk private/disks/msdos331.img --boot
```

## Hard disk C

1. Boot DOS from A. Enter `SMARTIO NEW DOS.IMG 32` or choose **New image** in the
   `SMARTIO` menu. The image is partitioned and formatted. C stays unchanged.
2. Run `REBOOT` and press **F2** or **Del** during POST. In BIOS Setup open
   **Drive C → Select image** and choose `DOS.IMG`. Leave the system floppy in A.
3. Choose **Exit & restart → Restart**. Press Enter at POST to boot DOS from A. The new disk
   is now in C. Enter `SYS C:`, then `COPY A:*.* C:` for `COMMAND.COM` and the DOS tools.
4. To boot from C, run `REBOOT`, open BIOS Setup again and choose **Drive A → Eject**,
   then **Exit & restart → Restart**. Press Enter at POST. **Ctrl+Alt+Del** skips Setup.

Sizes go from 5 to 256 MB. DOS does not start from a larger disk. For files only, up to
504 MB, create the image on the host, copy it to the root of the card, select it for
**Drive C** and run `FDISK` and `FORMAT C:`:

```sh
make -C firmware/8088-mainboard hard-disk HARD_DISK_MB=504
```

With a disk in A the computer starts from A. `FDISK` warns that other DOS versions may not
read a partition above 32 MB.

## Programs on B

Build with `make -C firmware/8088-mainboard TARGET`, copy the image to the card, select it
for **Drive B** and boot. Enter `B:`, then the command. Read/write access is needed to save.
Before replacing a writable image, [back it up](../README.md#private-files).

| Program | Target | Image | Command |
| --- | --- | --- | --- |
| [QuickBASIC 4.5](programs/quickbasic/README.md) | `quickbasic` | `qb45.img` | `QB` |
| [Digger](programs/digger/README.md) | `digger` | `digger.img` | `DIGGER` |
| [Prince of Persia 1.3](programs/pop/README.md) | `pop` | `pop.img` | `PRINCE` |
| [Zork I](programs/zork/README.md) | `zork` | `zork.img` | `ZORK1` |

`make games` builds all three games. All but Zork need local original files.

## Smart IO utility

`SMARTIO` changes the disks in A and B, creates disk images, sets up Wi-Fi, sets the DOS
clock and updates the module. Without arguments it opens a menu. A failed command sets ERRORLEVEL 1.

![SMARTIO menu: main page, image list, new image, Wi-Fi and the OTA question](../../docs/renders/msdos-smartio.png)

| Command | Action |
| --- | --- |
| `SMARTIO STATUS` | Show A, B, C and Wi-Fi |
| `SMARTIO TIME` | Set the DOS date and time from the ESP32 in UTC |
| `SMARTIO LIST` | List floppy and hard disk images and their drives |
| `SMARTIO B DATA.IMG` | Put an image in B, `/R` for read only. The same for A |
| `SMARTIO B /R`, `/W`, `/E` | Read only, read/write, eject. The same for A |
| `SMARTIO NEW GAMES.IMG 720` | Create a formatted floppy image of 360, 720 or 1440 KB on the card |
| `SMARTIO NEW WORK.IMG 32` | Create a formatted [hard disk](#hard-disk-c) image of 5 to 256 MB |
| `SMARTIO WIFI SCAN` | List networks, `key` marks a password |
| `SMARTIO WIFI JOIN network` | Ask for the password, connect and save |
| `SMARTIO WIFI ON`, `OFF`, `FORGET` | Connect to the saved network, disconnect, erase it |
| `SMARTIO OTA` | [Update over Wi-Fi](../../firmware/smart-io-module/README.md#update-over-wi-fi), restarts the computer |

- Close files on a disk before you change it. A BAT file must not be on the disk it changes.
- Only BIOS Setup can select, protect or eject the image in [drive C](#hard-disk-c).
- The computer also starts from the disk you leave in A.
- Keep `COMMAND.COM` on every disk you put in A if DOS started from A. DOS reads it again
  after large programs. Without it only a restart helps.
- Select names with a space in the menu.
- A new image never replaces a file. Its name has up to 12 characters before `.IMG`.
  Esc in the menu or Ctrl+C stops and removes it.

### Date and time

Save a network once with `SMARTIO WIFI JOIN network`. On power-up the module
connects and requests UTC over NTP. DOS picks up the date and time at boot.
File timestamps also use UTC.

DOS still boots without a network. If the clock becomes available later,
run `SMARTIO TIME` to apply it without restarting DOS. Check with `DATE` and
`TIME`, pressing Enter at each prompt to keep the value. Manual changes apply
to the running system and leave the ESP32 clock intact.

## Limits

| Program | Limit |
| --- | --- |
| `FORMAT B:` | Erases the image in B and keeps its size. `/S` makes it bootable. After selecting an image of another size, restart DOS with Ctrl+Alt+Del first. `/4`, `/N` and `/T` are not supported |
| `DISKCOPY` | Format a blank target first |
| `MODE` | Writes to PC video RAM |
| `PRINT`, `PRN` | No printer port, DOS reports `Not ready` |
| `GWBASIC` | Text only. Ctrl+Break works at `INPUT`, not in a running program. For graphics use [QuickBASIC](programs/quickbasic/README.md) |

Other programs that write to PC video RAM need an adapter. DOS leaves 556.8 KiB for
programs. The system files must keep their positions on the disk.

`make -C firmware/8088-mainboard test-msdos3` tests boot, disks, SMARTIO, GW-BASIC and
Norton Commander in the emulator, `test-quickbasic` and `test-dos-games` the programs on B.
