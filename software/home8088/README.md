# HOME8088 OS

A small single-task OS that reads FAT12 disks and runs COM programs through BIOS calls.
It has no file writes, subdirectories, program arguments or DOS INT 21h.

Build it with `make -C firmware/8088-mainboard bios os`, then
[boot the image](../README.md).

## Commands

Not case sensitive.

| Command | Action |
| --- | --- |
| `HELP` | List commands |
| `MEM` | Conventional RAM |
| `DIR` | List files |
| `RUN CITY` | [LCD animation](programs/citylights/README.md) |
| `RUN TIMER` | [LCD countdown timer](programs/timer/README.md) |
| `RUN TERMINAL` | [UART and LCD example](programs/terminal/README.md) |
| `RUN VIDEO` | Test video modes with **1** for 40×25, **2** for 80×25 or **3** for 320×200 CGA |
| `REBOOT` | Restart the BIOS |

Esc leaves a program.

## Program interface

A program is a COM file of up to 31,488 bytes (`ORG 100h`), loaded at `0600:0100` with
`DS=ES=SS=0600`, `SP=7FFC`, DF clear and interrupts enabled. `INT 20h` or a near `RET`
returns to the shell. See the [BIOS API and SDK](../../firmware/8088-mainboard/docs/bios-api.md).

| Physical range | Use |
| --- | --- |
| `00000..004FF` | IVT and BDA |
| `02000..03BFF` | Root directory buffer |
| `04000..051FF` | FAT buffer |
| `06000..0DFFF` | Program, PSP and stack |
| `10000..17FFF` | Kernel, 16 sectors, workspace and stack |
| Upper 32 KiB | BIOS |

## Disk

1.44 MB FAT12, one sector per cluster, root directory at LBA 19, data at LBA 33. The
[boot loader](boot.asm) loads the hidden `KERNEL.SYS` at `1000:0000`.
[make-os-image.py](../../firmware/8088-mainboard/scripts/make-os-image.py) builds the image.
