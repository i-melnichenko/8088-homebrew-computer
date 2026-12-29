# Smart I/O Module

ESP32-S3 module with a BLE keyboard, TFT display, microSD and Wi-Fi, PCB Rev 1.2.
[KiCad project](../hardware/smart-io-module/smart-io-module.kicad_pro),
[slot standard](expansion-module-standard.md),
[firmware guide](../firmware/smart-io-module/README.md).

## Jumpers

Change jumpers with power off.

| Jumper | Selects | Setting for the BIOS |
| --- | --- | --- |
| JP1 | `EXP_IO_CS5#`, A0h–BFh | Open |
| JP2 | `EXP_IO_CS6#`, C0h–DFh | Bridged. All functions use port C0h |
| JP3, JP4, JP5 | Keyboard IRQ5, IRQ6 or IRQ1 | At most one, see [Interrupt request](#interrupt-request) |
| JP6 (back) | TFT supply 3.3 V | Bridged |
| JP7 (back) | TFT supply 5 V | Open. Use it instead of JP6 only if the display accepts 5 V |

**Bridging JP6 and JP7 together shorts the 3.3 V and 5 V rails.** Rev 1.0 and 1.1
have no JP5 to JP7 and supply the TFT with a fixed 3.3 V.

## Wiring

**Power the DevKit from the slot only.** Remove it before connecting USB: D1 does not
isolate two supplies. Do not press BOOT in the slot, GPIO0 enables the U2 outputs.

The display is a 2.8-inch 240×320 SPI module with an ILI9341 and a microSD socket,
marked `2.8 TFT SPI 240*320 V1.2`.

| Module pin | Signal | Display pin |
| --- | --- | --- |
| J1.1 | GND | TFT 2 |
| J1.2 | VCC from JP6 or JP7 | TFT 1 |
| J1.3–J1.8 | CS, RESET, DC, MOSI, SCK, LED | TFT 3–8 |
| J1.9, J1.10 | MISO, GND | Leave open, also TFT SDO and touch |
| J2.1, J2.2 | GND, 3.3 V | Leave open, the card is powered through the TFT |
| J2.3–J2.6 | SD_CS, SD_MOSI, SD_MISO, SD_SCK | Same names on the SD header |

U2 (74HC595) is required for the TFT, microSD and interrupts. D3 (HOLD) is unused.

## Interrupt request

U2 pin 4 (QE) drives the keyboard request through D2 (anode on pad 2) to one jumper.

| Bridged | Route on mainboard Rev. 2 | BIOS **Info → Keyboard** |
| --- | --- | --- |
| None | | `Polling` |
| JP3 | J4.16, `EXP_IRQ5`, IR5 | `IRQ5` |
| JP4 | J4.17, `EXP_IRQ6`, IR6 | `IRQ6` |
| JP5 | J4.13, `EXP_IRQ1`, IR1 | `IRQ1` |

The BIOS detects and tests the route, and polls if the test fails or IRQ0 does not
work. See the [handshake](bios-api.md#smart-io-keyboard-notifications).

## F12 debugger

D4 (anode on pad 2) connects U2 pin 5 (QF) to NMI (J3.8). With it F12 stops any
program, without it only a program that calls the BIOS keyboard service.
See the [debugger guide](../firmware/8088-mainboard/README.md#f12-debugger).

## Mailbox

The CPU writes commands to U4 and reads replies from U8, both at C0h. Only the
foreground BIOS uses the port, programs call [INT 60h](bios-api.md#smart-io-requests).
Commands and replies are hexadecimal, sizes and bit numbers decimal.
Repeated samples of the same command do not change its reply.

| OUT | IN | Session |
| --- | --- | --- |
| F0 | 4B | Discovery, resets the session |
| F1 | C2 | Keyboard only |
| F5 | D5 | Keyboard and video |
| F6 | 7F | [Disk](#disk-protocol) and [network](#wi-fi-and-ota-protocol) transactions |

[Keyboard](bios-api.md#smart-io-key-payloads) and
[debugger](bios-api.md#smart-io-debugger) commands are
part of the BIOS API document.

## Graphics

A video word takes two strobes: the operation with the high nibble (reply 7F), then
90 OR the low nibble (reply D5). It restarts keyboard polling at 60.
The page of modes [04h and 13h](bios-api.md#smart-io-graphics)
is in ESP32 RAM. Text uses 8×8 or 4×8 glyphs in 25 rows of 9 or 10 pixels.

| Operation | Value (hex) | Meaning |
| --- | --- | --- |
| E0 | 46, 54 | Clear, home and select 40×25 or 80×25 text respectively, including from graphics |
| E0 | 55, 56 | Resume 40×25 or 80×25 text after F5h reconnect. Retain the page when the width matches |
| E0 | 57 | Keep the current frame on the display while the BIOS prepares the next one |
| E0 | 58 | Release the hold so the display can show the next complete frame |
| E0 | 00..27 | Set column 0..39 in text or mode 04h |
| E0 | 80..A7 | Set column 40..79 in 80-column text only |
| E0 | 28..40 | Set row 0..24 in text or mode 04h |
| E0 | 47, 48 | Hide or show the text cursor |
| E0 | 49 | No operation. Leaves D5h in U8 and replaces the last command in U4 |
| E0 | 4A | Enable the F12 break for this video session. The BIOS sends it once an OS runs |
| E0 | 4B | Fill the text page with spaces in the current attribute, keeping the cursor and text mode |
| E0 | 5A | Take the cursor position as the top left corner of the next text window |
| E0 | C0..D8 | Text only. Scroll the window from that corner to the cursor up by 0..24 rows |
| E0 | E0..F8 | Text only. Scroll the same window down by 0..24 rows |
| 80 | 00..FF | Teletype output in text or mode 04h. In text each cell keeps its attribute |
| A0 | 00..FF | Text attribute. Background in the high nibble, foreground in the low nibble |
| C0 | 00..FF | Write one literal CP437 text cell and advance without scrolling |
| E0 | 4C | Enter and clear mode 04h |
| E0 | 4E | Enter mode 13h and clear pixels and palette |
| E0 | 4D | In graphics, reply A0 OR the five held-key bits from INT 16h/AH=80h |
| E0 | 50..53 | Mode 04h teletype ink for operation 80 |
| E0 | 60..7F | Mode 04h pixel. Bit 4 selects XOR, bits 3..2 index the pixel, bits 1..0 select color |
| E0 | 80..BF | Mode 04h page offset bits 13..8 |
| 80 | 00..FF | Mode 13h page offset bits 15..8 |
| A0 | 00..FF | Set graphics page offset bits 7..0 |
| C0 | 00..FF | Write one byte and advance the offset. Four packed pixels in mode 04h, one pixel or DAC component in mode 13h |
| E0 | C0..FF | Mode 04h only. Set the six CGA color-select bits, initially 30h |

- A text window includes both corners. New rows get spaces in the current attribute,
  zero rows clear the window. The BIOS restores the cursor afterwards.
- A menu page is 57, 46, 47, attribute 70, 4B, the rows, 58. An edit sends only the
  changed rows between 57 and 58. The 40-column clear keeps the hold, the 80-column
  clear and both resume commands release it.
- Mode 13h keeps pixels at 0000..F9FF and 256 six-bit RGB triplets at FA00..FCFF.
  Writes past FCFF are ignored.
- The held-key bit for action is F1, in mode 13h also either Shift.

### Mode 13h burst writes

Available after 4E. Standard video words may come between packets.

| U4 command | U8 reply | Meaning |
| --- | --- | --- |
| B0..BF | 7F | Start a span with offset bits 15..12 |
| 00..7F | 70 | Offset bits 11..5 |
| C0..DF | Echo | Offset bits 4..0 |
| 00..BF | Echo | Literal byte |
| C0..DE | Echo | Repeat the preceding literal 1..31 additional times |
| E0..E3 then D0..DF | Echo each | Literal C0..FF, with bits 5..4 then 3..0 |
| EF | EF | Commit the span and resume keyboard polling at 60 |

Wait for two matching reply samples after each strobe. Successive commands and
successive replies must differ, so send a new literal after each repeat code.
A span holds up to 256 decoded bytes and is checked before the page changes.
F0 discards an incomplete span.

### Rectangle packets

Available after 4C and 4E. Only the start and the end are acknowledged.

| U4 bytes | U8 reply | Meaning |
| --- | --- | --- |
| 10..13 | 7F | Start. Bit 0 is bit 8 of the width, bit 1 alternates on retries |
| High, low | | Destination offset of the first row |
| Width, rows | | Low eight bits of the width and the number of rows |
| CRC | | CRC-8 of the start command and the four bytes above |
| Pixels | | Row by row. Rows are 320 bytes apart in mode 13h and 80 in mode 04h |
| Low, high | | 16-bit checksum |
| EF | A5 or 5A | Commit. 5A means that nothing was written |

- Mode 13h: the offset is the page offset, the packet ends at FD00 or below.
  Mode 04h: 80 × line + byte, ends at 3E80 or below. Smart IO interlaces the lines.
- A packet has up to 320 bytes of pixels.
- CRC-8: polynomial 07, initial value 0.
- Checksum: offset + width + 256 × rows + the pixels of each row as little-endian
  words. An odd row starts with a single byte.
- Timing: the first byte within 5 ms, each following one within 100 µs. Both sides
  disable interrupts during the packet.
- A packet with an error is rejected once the bus is quiet. The BIOS sends it up to
  four times, then treats the link as lost.
- U4 still holds EF afterwards. Send 49 before a word that starts with EF
  (CGA colors 30..3F).

## Disk protocol

Wait for each tagged reply before advancing.

| OUT | IN | Meaning |
| --- | --- | --- |
| F6 | 7F | Start or restart a transaction |
| 11 | A1 | List available images |
| 15 | A1 | Query or configure drives |
| 1B, 14 | A1 | Read or write by LBA on drive A |
| 18, 17 | A1 | Read or write by LBA on drive B |
| 19 | A1 | Read the parameters of hard disk C |
| 10, 1B, 14 | A1 | Check, read or write on hard disk C, with a long argument |
| 2x | A2 | Bits 11–8 of the argument, zero for list |
| 3x | A3 | Bits 7–4 |
| 4x | 5s | Bits 3–0, execute and return status. For 10 the reply is Ds |
| 50, 51 | Bh, Cl | Receive high and low nibbles of one byte. Sector reads are packed |
| 2h, 3l | Bh, Cl | Send high and low nibbles of one byte for write, checking both echoes |
| 51 | Ds | Commit a complete write and wait for status |

| Status | Meaning |
| --- | --- |
| 0 | Success, the data phase follows |
| 1, 2, 3 | Card not ready, volume unavailable, no images |
| 4, 5, 6 | Invalid image, read failure, invalid request |
| 7, 8, 9 | Write protected, write failure, CRC mismatch |
| A, B, C | Image used by the other drive, settings failure, empty drive |
| D, E | Clock synchronization pending, clock unavailable |
| F | [Image command](#new-images) unfinished, repeat it |

**List (11)** returns a count byte and 16 NUL-padded ASCII names of 17 bytes. The last digit
of the argument is 0 for floppy images or 1 for hard disks, the upper two are the page:
000 returns the first 16 floppies, 010 the next 16. A page with fewer names is the last
one, an empty page returns status 3. The module looks at the first 512 files on the card.

**Drives (15)** with argument 000 queries A and B. Otherwise the upper digit selects A (0),
B (1) or C (2) and the low byte is the action:

| Low byte | Action |
| --- | --- |
| 00 | Query C with argument 200 |
| 10–1F | Select image by zero-based index in the most recent page of the list |
| 20 | Set read-only |
| 30 | Set read/write |
| 40 | Eject |

The reply is 36 bytes. A and B return one record each, A first. A request for C returns
two identical records for the current disk.
The module checks the new image and saves the selection before switching its sector map.
Each record has a mode byte and a 17-byte name.
The low nibble is 0 for empty, 1 for read-only, 2 for read/write or 3 for
unavailable. The high nibble is 0 for 1.44 MB, 1 for 360 KB or 2 for 720 KB.
Empty and unavailable drives always have a zero high nibble. A read-only
360 KB disk therefore returns 11h. The BIOS strips the high nibble for INT 60h
and reports the geometry through [INT 13h](bios-api.md#int-13h--virtual-floppy).

The module saves only name and access in NVS under `smart-floppy`, keys `a`, `b` and `c`.
It determines capacity from the file length on every open and checks the
LBA against the selected file before seeking.

**Hard disk (19)** with argument 000 reads the parameters of C before the OS starts.
After a module restart, a sector request reopens the same image from the saved `c` key.
The reply has 37 bytes. Words carry the low byte first.

| Offset | Content |
| --- | --- |
| 0 | Cylinders, 3..1024 |
| 2 | Heads |
| 3 | 0000, FFFF, 00 |
| 8 | Control byte, 08 with more than eight heads |
| 9 | Zero |
| 12 | Last cylinder |
| 14 | Sectors per track |
| 15 | 0 no image, 1 read-only, 2 read/write, 3 unavailable |
| 16 | Number of sectors, 32 bits |
| 20 | Name[17] |

The first 16 bytes are a fixed disk parameter table with the access mode in its
reserved last byte. Without a usable image bytes 0–14 and 16–19 are zero.

**Long argument:** a sector of C has seven digits, sent as 2x 3x 2x 3x 2x 3x 4x: the
drive number 2 and a 24-bit LBA. LBA 012345 is 22 30 21 32 23 34 45. **Check (10)** reads
the sector from the card without a data phase.

**Read** returns 512 bytes in the
[packed format](bios-api.md#packed-reads). All replies end
with CRC-16/CCITT-FALSE, low byte first.

**Write:** after status 50 send 512 bytes and the CRC, then 51 once all 1,028 nibble
echoes match. The CRC starts with a little-endian address word, LBA for A and
LBA OR 1000 for B. For C it starts with the 32-bit argument, 02000000 OR LBA. For A
and B the command argument is the plain LBA. The module writes the
sector, syncs and reads it back before D0. If the final reply is lost, the BIOS drops
its cache and reports a failure without repeating the write.

After a transfer keyboard polling restarts at 60. F6 restarts an interrupted
transaction, F0 returns to discovery.

## Wi-Fi and OTA protocol

These operations use F6 framing with the fixed argument F57 and need neither a card
nor a video session. Sizes and states are decimal, strings are NUL-padded.

| OUT after F6h | Direction | Payload before CRC |
| --- | --- | --- |
| 1Ch | Read | 64 bytes. State, SSID[33], IPv4 text[16], signal text[14] |
| 1Dh | Write | 98 bytes. Action, SSID[33], password[64], or an [image command](#new-images) |
| 1Eh | Read | 409 bytes. Count followed by 12 records of SSID[33] and a locked flag (0 or 1) |
| 1Fh | Read | 12 bytes. UTC time, date and BIOS ticks at the same instant |

The clock reply uses packed BCD in bytes 0–7. The fields are hour (00–23),
minute, second, zero, century, two-digit year, month and day. Bytes 8–11 hold
the little-endian count of BIOS ticks since UTC midnight, scaled to 1,573,040
ticks per day. The usual CRC covers all 12 bytes. Until the first SNTP sync
the module returns 5Dh while connecting or waiting for time online, or 5Eh
when offline. Both statuses end the request without a data phase.

- Write CRCs start with the bytes 57 0F. Commit with 51 after all 200 echoes match.
  The BIOS never repeats a command after a lost reply.
- Actions: 1 scan, 2 connect to the saved network, 3 disconnect, 4 forget, 5 join,
  6 start OTA. Only join carries strings. The module never returns the password.

| State | Meaning |
| --- | --- |
| 0–3 | Offline, scanning, connecting, connected |
| 4 | Scan ready. Read 1Eh once to consume the result |
| 5–9 | Scan failed, no profile, join failed, save failed, no networks |
| 10–12 | Updater starting, ready on LAN, ready on fallback AP |
| 13–16 | Writing, startup failed, update complete, window expired |

During an [update](../firmware/smart-io-module/README.md#update-over-wi-fi) the module
answers only F6 with 1C.

### New images

Command 1Dh with action 7 creates a blank image on the card:

| Offset | Content |
| --- | --- |
| 0 | 7 |
| 1 | Level |
| 2 | Size in KB, 32 bits, low byte first |
| 6 | Name[17] |
| 23 | Reserved, 75 bytes |

- **Sizes:** 360, 720 and 1440 for a floppy, 5120..262144 for a hard disk, which is cut
  to whole cylinders of 16 heads and 63 sectors.
- **Levels:** 1 starts, 32 is the full size, 33 gives the file its name. Send them in order
  with the same size and name. Until then the file is `SMARTIO.TMP`. Lower levels make it
  shorter, 0 removes it.
- A request works for about two seconds. Status F asks for the same command again.
- **Errors:** A the name is taken, B the card is full, C the hard disk is in more
  than 128 fragments, 6 wrong size, name or order.
- A floppy is erased as a whole. On the hard disk only the partition table, boot sector,
  FATs and root directory are written, free sectors keep what the card held.

### Delete and rename

Command 1Dh with action 8 deletes an image, with action 9 renames it:

| Offset | Content |
| --- | --- |
| 0 | 8 or 9 |
| 1 | Zero, 5 bytes |
| 6 | Name[17] |
| 23 | New name[17], zero for action 8 |
| 40 | Zero, 58 bytes |

- The name does not have to be in the last list. After a success read the list again
  before you select an image.
- A hard disk is shortened from its end, each request works for about two seconds. Status F
  asks for the same command again. An interrupted one leaves a shorter file with the same
  name, delete it again.
- **Errors:** D drive A, B or C holds the image, 4 no such image, 7 the file to delete has
  the read-only attribute, A the new name is taken, 6 invalid name.

## Board checks and fabrication

From the repository root, run `make check-smart-io-module gerbers-smart-io-module`.
Reports go to `private/build/checks/` and Gerbers and drill files to
`private/build/gerbers/smart-io-module.zip`.

## Bill of materials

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
