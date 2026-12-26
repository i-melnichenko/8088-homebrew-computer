# QNX 2.21

Experimental port for the revision-2 board. Requires a PIC, a PIT and **512 KiB of RAM**.

## Build

Supply the original 1993 **QNX 2.21 for AT and PS2**
[3.5-inch disk](https://winworldpc.com/product/qnx/22) as a raw image. The
[builder](../../firmware/8088-mainboard/scripts/make-qnx-image.py) accepts only SHA-256
`9855e70e5f3ada86ca01e1994890615da94e44bbde3612e4a7ed215811cb5591`.

```sh
make -C firmware/8088-mainboard bios qnx QNX_IMAGE=/absolute/path/to/qnx.img
```

The default path is `firmware/8088-mainboard/disks/qnx221-original.img`. The result is
`build/qnx221.img`.

## Boot

[Boot the image](../README.md) and log in as `qnx`. Over UART the progress dots can take
several minutes. `The system date is not defined` is expected without an RTC.

QNX writes to the image. For UART use a copy under `firmware/8088-mainboard/disks/` or
`--disk-readonly`.

## Adapter and limits

[io.asm](io.asm) patches the loader and the real-mode kernel `os.2.21pcat`. The other
kernel, `os.2.21atp`, requires protected mode.

- Disk, text and keyboard go through INT 13h, 10h and 16h. The keyboard interrupt and
  COM1 stay with the BIOS.
- IRQ0 runs at 20 Hz. Tasks do not switch inside the ROM, so there are no real-time
  guarantees.
- One floppy and one text console. Extended keys, full-screen programs, formatting, hard
  disks and networking are untested.

`make -C firmware/8088-mainboard test-qnx` checks boot, login, commands and file writes in
the emulator. UART login, `pwd` and `tsk` were tested on the board.
