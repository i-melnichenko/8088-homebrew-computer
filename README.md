# 8088 Homebrew Computer

An open-source, modular Intel 8088 computer with an IBM PC/XT-style BIOS and two
custom expansion slots. It runs MS-DOS 3.31, QNX 2.21 and its own HOME8088 OS.
Programs that access PC video memory or the keyboard controller directly need
adaptation.

| Mainboard Rev. 2.0, front | Left side |
| --- | --- |
| [![Front render](docs/renders/rev2.0-front.png?1)](docs/renders/rev2.0-front.png?1) | [![Left-side assembly render](docs/renders/rev2.0-left.png?1)](docs/renders/rev2.0-left.png?1) |

## Quick start

Build the BIOS, the HOME8088 disk image and the host tool, then boot over UART.
Requires make and Docker:

```sh
make bios os boardctl
bin/boardctl -port /dev/cu.usbserial-XXXX terminal \
  --disk private/build/home8088.img --boot
```

Program the first `private/build/bios.bin` into the EEPROM with an external programmer,
later ones with [boardctl](tools/boardctl/README.md#eeprom-update). With a Smart IO
module, boot from [microSD](firmware/smart-io-module/README.md#microsd) without a host.

## Releases

Push a new tag on a commit containing the release workflows. GitHub Actions
publishes a [release](https://github.com/i-melnichenko/8088-homebrew-computer/releases)
after the corresponding build and tests pass. Program tags have three decimal
components, board tags the two of the revision on the PCB, without leading zeros.
Firmware and PCB revisions are independent.

| Example tag | Release |
| --- | --- |
| `bios-v1.0.0` | 32 KiB EEPROM image `8088-bios-v1.0.0.bin` and `SHA256SUMS`. The BIOS displays `1.0.0` (maximum 9 characters). |
| `smart-io-fw-v1.0.0` | Source only. [Build locally](firmware/smart-io-module/README.md#flash-over-usb) with your own OTA identity. The firmware does not embed the tag. |
| `boardctl-v1.0.0` | [boardctl](tools/boardctl/README.md) for macOS and Linux, arm64 and amd64, as `boardctl-v1.0.0-<platform>.tar.gz`, and `SHA256SUMS` |
| `mainboard-v2.0` | Gerbers and drill files of the [mainboard](hardware/8088-mainboard) `8088-mainboard-rev-2.0.zip` and `SHA256SUMS` |
| `smart-io-module-v1.2` | The same for the [Smart I/O Module](docs/smart-io-module.md), `smart-io-module-rev-1.2.zip` |

## Documentation

| Topic | Document |
| --- | --- |
| BIOS build, menu, diagnostics, debugger | [Mainboard firmware](firmware/8088-mainboard/README.md) |
| INT 10h, 13h–16h, 1Ah and 60h | [BIOS API](docs/bios-api.md) |
| HOME8088, MS-DOS, QNX, games | [Operating systems](software/README.md) |
| Keyboard, TFT, microSD, Wi-Fi | [Smart IO firmware](firmware/smart-io-module/README.md) |
| Serial console, disk, EEPROM | [boardctl](tools/boardctl/README.md), [UART protocol](docs/uart-protocol.md) |
| Expansion hardware | [Slot standard](docs/expansion-module-standard.md), [Display Module](docs/display-module.md), [Smart I/O Module](docs/smart-io-module.md) |

## Architecture

![8088 Homebrew Computer architecture](docs/architecture-overview.svg)

| Memory | Function |
| --- | --- |
| `00000h–9FFFFh` | 640 KiB SRAM, five 128 KiB banks |
| `A0000h–BFFFFh` | `EXP_MEM_CS5#`, both slots |
| `C0000h–DFFFFh` | `EXP_MEM_CS6#`, both slots |
| `E0000h–FFFFFh` | 28C256 boot ROM, 32 KiB mirrored |

| I/O ports | Device |
| --- | --- |
| `20h–21h` | 8259A PIC |
| `40h–43h` | 8254 PIT |
| `80h–9Fh` | `EXP_IO_CS4#`, both slots |
| `A0h–BFh` | `EXP_IO_CS5#`, both slots |
| `C0h–DFh` | `EXP_IO_CS6#`, both slots |
| `3F8h–3FFh` | GM16C550 UART, mirrored by partial decoding |

- **RAM:** install one to five chips in order from RAM0. Leave unused sockets at
  the end. A gap between chips blocks disk boot.
- **Interrupts:** IR0 is the PIT, IR4 the UART, IR1–IR3 and IR5–IR7 the expansion
  lines `EXP_IRQ1`–`EXP_IRQ3` and `EXP_IRQ5`–`EXP_IRQ7`. Each input has a 10 kΩ
  pull-down.
- **Timer:** PIT channel 0 runs at 1.1931817 MHz. Divisor 65,536 gives 18.2065 Hz.
- **Serial port:** 9600 8N1 on `J9` (`GND`, `TXD`, `RXD`), 5 V TTL. Connect a CP2102
  USB adapter that accepts 5 V levels: ground to ground, `TXD` and `RXD` crossed,
  its power pin open. RS-232 needs a MAX232-type converter.

## Bill of materials

Derived from [`hardware/8088-mainboard`](hardware/8088-mainboard) for Rev. 2.0. Use sockets for the ICs.
`make gerbers-8088-mainboard` exports the Gerbers and drill files to `private/build/gerbers/`.

| Designators | Qty. | Part / value | Footprint / notes |
| --- | ---: | --- | --- |
| U1 | 1 | Intel 8088, minimum mode | DIP-40, 15.24 mm socket footprint |
| U2, U3 | 2 | 74LS373 | DIP-20, 7.62 mm socket footprint |
| U4 | 1 | 74LS245 | DIP-20, 7.62 mm socket footprint |
| U5 | 1 | 8284 clock generator / driver | DIP-18, 7.62 mm socket footprint |
| U6, U7 | 2 | 74LS138 | DIP-16, 7.62 mm socket footprint |
| U8 | 1 | 28C256 EEPROM | DIP-28 socket footprint; 3M 228-1277-00-0602J |
| U9–U13 | 5 | AS6C1008-55PCN SRAM | DIP-32, 15.24 mm socket footprint |
| U14 | 1 | GM16C550 UART | DIP-40, 15.24 mm socket footprint |
| U15 | 1 | 8259A-2 programmable interrupt controller | DIP-28, 15.24 mm socket footprint |
| U16 | 1 | 8254 programmable interval timer | DIP-24, 15.24 mm socket footprint |
| U17 | 1 | 74LS74 | DIP-14, 7.62 mm socket footprint |
| Q1 | 1 | NDP6020P P-channel MOSFET | TO-220-3, horizontal tab-down |
| Y1 | 1 | 14.31818 MHz crystal | HC-49/U, vertical |
| Y2 | 1 | 1.8432 MHz crystal | HC-49/U, vertical |
| R1–R3, R5–R7, R9–R10, R12, R15–R18, R21–R28 | 21 | 10 kΩ | 0805 SMD |
| R8, R19 | 2 | 1 kΩ | 0805 SMD |
| R11, R20 | 2 | 2 kΩ | 0805 SMD |
| R4 | 1 | 680 Ω | 0805 SMD |
| R13 | 1 | 1 MΩ | 0805 SMD |
| R14 | 1 | 1.5 kΩ | 0805 SMD |
| R29–R44 | 16 | 33 Ω | 0805 SMD; series isolation of the `D0…D7` branches for Exp0 and Exp1 |
| C1–C4, C6–C14, C18–C21 | 17 | 100 nF ceramic | 0805 SMD |
| C5 | 1 | 10 µF electrolytic | Radial, 1.50 mm pitch |
| C15 | 1 | 220 µF electrolytic | Radial, 2.00 mm pitch |
| C16 | 1 | 22 pF ceramic | 0805 SMD |
| C17 | 1 | 47 pF ceramic | 0805 SMD |
| D1 | 1 | Reset LED | 0805 SMD |
| D2 | 1 | Power LED | 0805 SMD |
| SW1 | 1 | 3-position DIP switch | SPST ×3, 2.54 mm pitch |
| SW2 | 1 | Reset pushbutton | 6 mm THT tactile switch |
| J1 | 1 | 10-pin connector | 1×10 pin header, 2.54 mm pitch |
| J2 | 1 | External reset connector | 1×2 pin header, 2.54 mm pitch |
| J3 | 1 | External clock connector | 1×2 pin header, 2.54 mm pitch |
| J4, J6 | 2 | Expansion connectors (Exp0-A, Exp1-A) | 2×20 pin socket, 2.54 mm pitch |
| J5, J7 | 2 | Expansion connectors (Exp0-B, Exp1-B) | 2×10 pin socket, 2.54 mm pitch |
| J8 | 1 | 5 V power input | 2-pin Phoenix MKDS-1,5, 5.08 mm pitch |
| J9 | 1 | CP2102 module connector | 1×3 pin header, 2.54 mm pitch |
| J10, J11 | 2 | 4-pin auxiliary connectors | 1×4 pin header, 2.54 mm pitch |

## Links

- [DIY EEPROM Programmer](https://github.com/erikvanzijst/eeprom)
