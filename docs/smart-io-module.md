# Smart I/O Module configuration

This guide covers the Smart I/O Module PCB Rev 1.2 in
`hardware/kicad/smart-io-module/`. The expansion slot follows Rev.2
of the [expansion module standard](expansion-module-standard.md).

## Design files

[KiCad project](../hardware/kicad/smart-io-module/smart-io-module.kicad_pro)

## Bill of materials

The table below is derived from the KiCad PCB. It includes both through-hole
and SMD components.

| Designators | Qty. | Part / value | Footprint / notes |
| --- | ---: | --- | --- |
| U1 | 1 | ESP32-S3-DevKitC | DevKitC module footprint |
| U2 | 1 | 74HC595 | DIP-16, 7.62 mm socket footprint |
| U3 | 1 | 74LS02 | DIP-14, 7.62 mm socket footprint |
| U4, U8 | 2 | 74LS373 | DIP-20, 7.62 mm socket footprint |
| U5–U7 | 3 | SN74LVC245AN | DIP-20, 7.62 mm socket footprint |
| R1, R5–R7 | 4 | 10 kΩ | 0805 SMD |
| R2 | 1 | 330 Ω | 0805 SMD |
| R3, R4, R9–R16 | 10 | 33 Ω | 0805 SMD |
| R8 | 1 | 1 kΩ | 0805 SMD |
| C1–C7 | 7 | 100 nF ceramic | 0805 SMD |
| C8 | 1 | 220 µF electrolytic | Radial, 2.00 mm pitch |
| C9 | 1 | 4.7 µF ceramic | 1206 SMD, bottom side, U1 EN to GND |
| D1 | 1 | SS14 | SMA Schottky diode |
| D2 | 1 | BAT54WS | SOD-323 Schottky diode for optional keyboard IRQ |
| D3 | 1 | BAT54WS | SOD-323, unused HOLD output |
| D4 | 1 | BAT54WS | SOD-323, optional NMI for the F12 debugger |
| J1 | 1 | TFT connector | Right-angle 1×10 male header, 2.54 mm pitch |
| J2 | 1 | SD connector | Right-angle 1×6 male header, 2.54 mm pitch |
| J3 | 1 | Expansion connector A | Right-angle 2×20 male header, 2.54 mm pitch |
| J4 | 1 | Expansion connector B | Right-angle 2×10 male header, 2.54 mm pitch |
| JP1–JP5 | 5 | Open solder jumpers | Front, I/O address and keyboard IRQ selection |
| JP6, JP7 | 2 | Open solder jumpers | Back, TFT supply selection |

## TFT display and microSD module

The board is designed to connect a **2.8-inch, 240×320 SPI TFT module based on
the ILI9341**, with an integrated microSD-card socket.
The pictured module is marked `2.8 TFT SPI 240*320 V1.2` and exposes the TFT
and microSD interfaces on the same SPI bus.

`J1` connects the TFT interface; `J2` connects the microSD interface. The
devices share the SPI clock and data lines, and use independent chip-select
signals, `TFT_CS` and `SD_CS`. The TFT additionally uses `TFT_RST` and
`TFT_DC`.

On Smart I/O Rev 1.2, J1 pin 2 (VCC) has no supply until you bridge a
jumper on the back of the board. With power disconnected, bridge **JP6
for 3.3 V** or **JP7 for 5 V**. Use JP7 only if the display accepts a 5 V
supply. **Bridging both jumpers shorts the 3.3 V and 5 V rails.**

J1 pin 8 (LED) and J2 pin 2 (microSD) stay at 3.3 V. The selector does
not change the SPI logic levels. On Smart I/O Rev 1.0 and 1.1, J1 pin 2
is fixed at 3.3 V.

For the four-pin SD header on the red V1.2 display PCB, power already comes
through the TFT wiring. Connect J2 pins 3, 4, 5 and 6 to SD_CS, SD_MOSI,
SD_MISO and SD_SCK respectively with power off. Leave J2 pins 1 and 2 free.
The TFT SDO pin must remain disconnected. GPIO42 also drives U8 during
mailbox replies. Install [SD-aware firmware](../firmware/smart-io-module/README.md#microsd)
before connecting the socket.

## I/O chip-select

The PCB has no factory-selected I/O window: `JP1` and `JP2` are open solder
jumpers. Before installing the module, bridge exactly one jumper.

| Jumper to bridge | Selected signal | I/O window |
| --- | --- | --- |
| `JP1` | `EXP_IO_CS5#` | `A0h`–`BFh` |
| `JP2` | `EXP_IO_CS6#` | `C0h`–`DFh` |

Do not bridge both jumpers. The selected window must not be assigned to any
other installed module.

The standard 8088 BIOS probes C0h for an optional BLE keyboard. Use JP2
for BIOS input, TFT and microSD or keep C0h free when the module is absent. JP1 works with
the standalone KBD5 and OTA5 utilities. See the [firmware guide](../firmware/smart-io-module/README.md)
for the keyboard assembly configuration, pairing and OTA instructions.

## Graphics

The current PCB routes A0..A2 to the ESP32 through U6. J4 pin 11
(`EXP_MEM_CS5#`) ends at the connector. JP1 and JP2 select I/O cycles
only. Direct A0000h or B8000h access would require hardware address decoding
and bus-visible storage. [Modes 04h and 13h](../firmware/8088-mainboard/docs/bios-api.md#smart-io-graphics)
share a page in ESP32 RAM through the existing C0h mailbox.

Each standard video word uses two strobes. The first carries the operation and high
nibble and returns 7Fh. The second carries 90h OR the low nibble and normally
returns D5h. A completed word restarts keyboard polling at 60h.

| Operation | Value (hex) | Meaning |
| --- | --- | --- |
| E0 | 4C | Enter and clear mode 04h, reply D6. Legacy D5 indicates no support |
| E0 | 4E | Enter mode 13h and clear pixels and palette, reply D6. Legacy D5 indicates no support |
| E0 | 4F | Enable burst writes for the current mode 13h session. DE enables bursts, D5 keeps standard writes |
| E0 | 4D | In graphics, reply A0 OR the five held-key bits from INT 16h/AH=80h |
| E0 | 46 | Clear and restore the text page |
| E0 | 50..53 | Mode 04h teletype ink for operation 80 |
| E0 | 60..7F | Mode 04h pixel. Bit 4 selects XOR, bits 3..2 index the pixel, bits 1..0 select color |
| E0 | 80..BF | Mode 04h page offset bits 13..8 |
| 80 | 00..FF | Mode 13h page offset bits 15..8 |
| A0 | 00..FF | Set page offset bits 7..0 |
| C0 | 00..FF | Write one byte and advance the offset. Four packed pixels in mode 04h, one pixel or DAC component in mode 13h |
| E0 | C0..FF | Set the six CGA color-select bits |

Mode 13h stores 320×200 indices in row order at 0000..F9FF and the
256 RGB triplets at FA00..FCFF. The TFT converts the six-bit components
to RGB565. The module ignores writes past FCFF. Either Shift or F1 sets
the action bit in mode 13h. F1 alone sets it in mode 04h.
F12 temporarily displays the debugger over the retained page.

### Mode 13h burst writes

After a successful 4E request the BIOS probes 4F once. Both ends still
accept standard video words between packets. A mode change or session
reset clears the negotiation. Values in the table are hexadecimal.

| U4 command | U8 reply | Meaning |
| --- | --- | --- |
| B0..BF | 7F | Start a span with offset bits 15..12 |
| 00..7F | 70 | Offset bits 11..5 |
| C0..DF | Echo | Offset bits 4..0 |
| 00..BF | Echo | Literal byte |
| C0..DE | Echo | Repeat the preceding literal 1..31 additional times |
| E0..E3 then D0..DF | Echo each | Literal C0..FF, with bits 5..4 then 3..0 |
| EF | EF | Commit the span and resume keyboard polling at 60 |

Wait for two matching reply samples after each strobe. U4 retains its
value, so successive commands and successive replies must differ.
For long runs send a new literal after each repeat code. The receiver
buffers up to 256 decoded bytes and checks the destination before updating
the page or palette. While receiving a span it defers TFT painting and
treats bytes below F0 as packet data. F0 resets the session and discards
any incomplete span.

## Disk protocol

The [BIOS](../firmware/8088-mainboard/bios/pc/sd.inc) and
[ESP32](../firmware/smart-io-module/src/sd_link.h) share the C0h latches with
keyboard and video. Only the foreground BIOS accesses this port. Wait for
each tagged reply before advancing. Repeated samples of the same latch
must preserve the reply and the current position. All values below are hex.

| OUT | IN | Meaning |
| --- | --- | --- |
| F6 | 7F | Start or restart a transaction |
| 11, 12, 13 | A1 | List, mount read-only by zero-based index, read by LBA |
| 14, 1A, 1B | A1 | Write by LBA, mount read/write by index, packed read by LBA |
| 2x | A2 | Bits 11–8 of the argument, zero for list |
| 3x | A3 | Bits 7–4 |
| 4x | 5s | Bits 3–0, execute and return status |
| 50, 51 | Bh, Cl | Receive high and low nibbles of one byte for list, mount or ordinary read |
| 2h, 3l | Bh, Cl | Send high and low nibbles of one byte for write, checking both echoes |
| 51 | Ds | Commit a complete write and wait for status |

Status 0 starts the data phase. Other statuses end the request. Codes 1–6
mean card not ready, volume unavailable, empty catalog, invalid image,
read failure and invalid request. Codes 7–9 mean write protection, write
failure and CRC mismatch. The BIOS retries a 1A mount as 12 only for
status 6 (old firmware) or 7 (protected image).

A list returns one count byte and sixteen 17-byte NUL-padded ASCII names.
Both mounts return sector zero. Reads return one 512-byte sector using
ordinary nibbles or the [packed format](../firmware/8088-mainboard/docs/bios-api.md).
Replies end with CRC-16/CCITT-FALSE, low byte first.

After write status 50h, send 512 bytes and a little-endian CRC-16/CCITT-FALSE
over the two-byte little-endian LBA followed by those 512 bytes. Send 51h
only after all 1,028 nibble echoes match. The module checks the CRC and
mount permissions, overwrites the sector in the existing image and calls
`f_sync`. It verifies each physical block by reading it back. D0h confirms
success. A lost final reply leaves the result uncertain, so the BIOS
discards its cache and reports failure without replaying the write.

The next keyboard poll in video mode starts at 60h after a successful transfer.
An interrupted transaction can restart with F6h or return to keyboard
discovery with F0h. A disk failure never redirects a guest request to UART.

## Interrupt request

Keep JP2 for C0h. Rev 1.2 adds JP5 for hosts that accept keyboard IRQ1.
With power disconnected, check that U2 (74HC595) and D2 (BAT54WS) are
fitted. U2 pin 4 (QE) drives D2 pad 2 (anode). Pad 1 (cathode, marked end)
goes to the common side of JP3, JP4 and JP5. **Bridge at most one IRQ
jumper.** Leave all IRQ jumpers open for polling.

| IRQ jumper | Route on the rev 2 mainboard | BIOS Info → Keyboard |
| --- | --- | --- |
| All open | No IRQ connection | `Polling` |
| JP3 (preferred) | J4 pin 16 → EXP_IRQ5 → U15 IR5, R26 pull-down | `IRQ5` |
| JP4 | J4 pin 17 → EXP_IRQ6 → U15 IR6, R27 pull-down | `IRQ6` |
| JP5 (Rev 1.2) | J4 pin 13 → EXP_IRQ1 | Requires a BIOS with IRQ1 support |

Here J4 is the module's expansion connector B. D3 connects U2 QG to CPU
HOLD (J4 pin 3). The firmware keeps QG low even when D3 is fitted.

The [standard BIOS](../firmware/8088-mainboard/bios/smart_keyboard.inc)
probes IRQ5 and IRQ6 only. Leave JP5 open with this BIOS.
After a successful IRQ0 test, the BIOS looks for a keyboard IRQ offer and
verifies delivery through the edge-triggered 8259A. A missing jumper or
failed test leaves the keyboard in polling mode. The menu's **IRQ test**
checks IRQ0. On the TFT, highlight **Info** and read **SMART KBD** at
the bottom of the right pane. On the LCD, open **Info** and scroll down.
See the [keyboard protocol](../firmware/8088-mainboard/docs/bios-api.md#smart-io-keyboard-notifications).

## F12 debugger

The [BIOS debugger](../firmware/8088-mainboard/README.md#f12-debugger)
uses the BLE keyboard and TFT on C0h. For an asynchronous break, fit D4
with power off. U2 pin 5 (QF) drives D4 pad 2 (anode). Pad 1 (marked
cathode) goes to J3 pin 8, the mainboard NMI input. This path is independent
of JP3, JP4 and JP5. With D4 omitted, BIOS can still see F12 on the next keyboard
poll. A program looping with no BIOS calls needs D4.

The ESP32 pulses QF once per accepted break with both SPI devices deselected.
It preserves any pending keyboard request on QE and waits for a microSD
transaction to finish. Only an OS video session can enable the pulse.

## Assembly record

Record the actual resource allocation for each assembled system:

| Field | Value |
| --- | --- |
| Bridged I/O chip-select jumper | _to be recorded at assembly_ |
| Selected I/O window | _derived from jumper_ |
| Bridged IRQ jumper, or `none` | _to be recorded at assembly_ |
| Internal I/O-port assignments | _to be recorded by firmware configuration_ |
