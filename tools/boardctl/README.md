# boardctl

Host tool for the revision-2 board over [UART](../../docs/uart-protocol.md), 9600 8N1.

```sh
cd tools/boardctl
go build -o boardctl ./cmd
./boardctl -port /dev/cu.usbserial-XXXX info
```

Only one program can use the port. If the board does not answer, press Reset.

## Commands

| Command | Purpose |
| --- | --- |
| `info`, `ping` | System information, connection check |
| `terminal [--disk IMAGE [--disk-readonly] [--boot]]` | Console, optionally with a floppy image |
| `keyboard` | Send keys, the output stays on the board's display |
| `console` | Raw serial console |
| `ram`, `ram-test` | RAM banks, full RAM test. **Erases RAM** |
| `irq-test` | Timer interrupt test |
| `dump --addr ADDRESS --size BYTES [--output FILE]` | Read RAM, 00000..9FFFF |
| `write --addr ADDRESS FILE` | Write and verify RAM, 08800..0FBFF |
| `bios-write [--reset] [--timeout DURATION] FILE` | Write and verify the EEPROM |
| `bios-read [--output FILE] [--verify FILE]` | Save or compare the EEPROM |
| `bios-flasher-mode` | Only start the EEPROM updater |
| `reset` | Restart the board |

Ctrl-C exits. While an OS runs, only `terminal`, `keyboard`, `console` and `ping` work.

## Boot a disk image

```sh
./boardctl -port /dev/cu.usbserial-XXXX terminal \
  --disk ../../firmware/8088-mainboard/build/home8088.img --boot
```

- `--disk` accepts raw 360 KB, 720 KB and 1.44 MB images (368,640, 737,280 and
  1,474,560 bytes). `boardctl` selects the geometry by file length. Writes change
  the file in place. Use `--disk-readonly` for originals.
- A build can replace its image. Keep a working copy in
  [`private/disks/`](../../software/README.md#private-files) at the repository root.
- Ctrl-C detaches, the OS keeps running. Reconnect with the same options without
  `--boot`. After a cold reset use `--boot` again.
- **Ctrl+Alt+Del** [reboots from drive A](../../firmware/8088-mainboard/docs/bios-api.md#warm-boot)
  and keeps the session open. This works in `keyboard` and `terminal` when the
  host sends the [xterm sequence](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html)
  `ESC [ 3 ; 7 ~` (or `ESC [ 3 ; 8 ~` with Shift).
- Booting needs a working PIC and PIT.

## EEPROM update

```sh
./boardctl -port /dev/cu.usbserial-XXXX bios-write --reset \
  ../../firmware/8088-mainboard/build/bios.bin
```

SW1 must permit writing. The file must have 32,768 bytes. boardctl compares the SHA-256
of the whole EEPROM and only then resets.

**If a write is interrupted, keep the board powered** and run `bios-write` again. It finds
the next block, which can take a minute, and continues. After a failed block (status 19)
use the same file. If power is lost, the EEPROM needs an external programmer.
