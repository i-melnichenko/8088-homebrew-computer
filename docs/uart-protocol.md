# UART protocol 2.0

Binary protocol between the BIOS and [boardctl](../tools/boardctl/README.md),
9600 baud, 8N1.

## Framing

A packet is `00 + COBS(raw) + 00`. Integers are little endian.

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | u8 | Frame version: 02h |
| 1 | u8 | Command; responses set bit 7 |
| 2 | u8 | Sequence number |
| 3 | u16 | Payload length, 0..128 |
| 5 | bytes | Payload only; no implicit address field |
| 5+length | u16 | CRC-16/CCITT-FALSE of header and payload |

- The CRC starts at FFFFh with polynomial 1021h, no reflection, no final XOR.
  `123456789` gives 29B1h.
- Packets with invalid COBS, CRC, length or version are discarded. A zero byte
  resynchronizes reception.
- One request at a time. The response repeats command and sequence and starts with a
  status byte. A retry repeats command, sequence and payload exactly.

## Commands

| Command | ID | Request | Success response including status |
| --- | --- | --- | --- |
| PING | 01h | empty | 0 |
| INFO | 02h | empty | 0, ASCII summary |
| RESET | 03h | empty | 0, then restart |
| BIOS_FLASHER_MODE | 04h | empty | 0 from the RAM updater |
| BIOS_WRITE | 05h | address:u32, data:1..124 | 0 |
| BIOS_READ | 06h | address:u32, length:u16 (1..127) | 0, bytes |
| MEMORY_READ | 07h | address:u32, length:u16 (1..127) | 0, bytes |
| MEMORY_WRITE | 08h | address:u32, data:1..124 | 0 |
| KEYBOARD_MODE | 09h | mode:u8 | 0, OS-running:u8 |
| KEYBOARD_EVENT | 0Ah | ASCII:u8, scan:u8 | 0, OS-running:u8 |
| RAM_INFO | 0Bh | empty | 11-byte snapshot |
| RAM_TEST | 0Ch | action:u8, optional confirmation | 31-byte snapshot |
| TERMINAL_POLL | 0Dh | empty | 0, OS-running:u8, output:0..64 |
| IRQ_TEST | 0Eh | empty | 0, result:u8, received:u16, target:u8 |
| DISK_MOUNT | 0Fh | empty, writable:u8, or writable:u8 + format:u8 | 0 |
| DISK_BOOT | 10h | empty | 0, then boot handoff |
| DISK_POLL | 11h | empty | 0, pending:u8, id:u16, LBA:u16, received:u16 |
| DISK_DATA | 12h | id:u16, offset:u16, error:u8, data:0..120 | 0 |
| DISK_WRITE_DATA | 13h | id:u16, offset:u16 | 0, id:u16, offset:u16, data:1..120 |
| DISK_WRITE_ACK | 14h | id:u16, BIOS-status:u8 | 0 |

| State | Accepted commands |
| --- | --- |
| Idle monitor | All except BIOS_WRITE and BIOS_READ |
| OS running | PING, KEYBOARD_*, TERMINAL_POLL, disk transfers and a DISK_BOOT retry, handled inside BIOS calls. Others return 11, BIOS_WRITE 17 |
| RAM updater | PING, RESET, BIOS_*. Others return 20 |

## Status values

| Decimal | Meaning |
| --- | --- |
| 0 | Success |
| 1 | Unknown command |
| 5 | Invalid common/RAM/IRQ request |
| 10 | RAM diagnostic busy |
| 11 | Operating system/device ownership busy |
| 12 | Invalid keyboard/terminal/disk transport request |
| 13 | Keyboard queue full |
| 14 | Invalid memory range/request |
| 17 | EEPROM operation unavailable in ROM monitor |
| 18 | Invalid EEPROM/boot/disk state, request or range |
| 19 | EEPROM programming or readback failure |
| 20 | RAM updater active; other commands unavailable |
| 21 | PIC missing |
| 22 | PIT missing |
| 24 | PIT counter not counting at POST |

## RAM information and diagnostic

RAM_INFO:

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | u8 | Status |
| 1 | u8 | POST-approved bank mask, bits 0..4, consecutive from RAM0 up to the first failed probe |
| 2 | u8 | Working bank, always 0 |
| 3 | u8 | Flags: bit 0 diagnostic running, bit 1 heartbeat supported |
| 4 | u32 | Total usable RAM bytes |
| 8 | u16 | Contiguous conventional memory in KiB |
| 10 | u8 | Diagnostic state |

RAM_TEST actions: 0 reads the status, 1 with a second byte A5h starts, 2 cancels and
keeps the results. A START with the same sequence is a retry. Status snapshot:

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | u8 | Status |
| 1 | u8 | State: 0 idle, 1 running, 2 complete, 3 cancelled |
| 2 | u8 | Bank mask |
| 3 | u8 | Working bank, always 0 |
| 4 | u8 | Phase 0..10 |
| 5 | u32 | Last 16-byte block physical address |
| 9 | u32 | Successful verifications |
| 13 | u32 | Failed verifications |
| 17 | u32 | Planned verifications: chip count × 655360 |
| 21 | u32 | First failing physical address |
| 25 | u8 | Expected byte |
| 26 | u8 | Actual byte |
| 27 | u32 | Processed 16-byte slices |

- The ten phases write and verify 00, FF, 55, AA and an address-dependent byte in all
  approved banks. BIOS data and stack are saved and restored.
- After an error the test continues and keeps the first mismatch.
- A remote test stops 37 ticks (two seconds) after the last START or STATUS, without
  a verified PIT after a software timeout.

MEMORY_READ covers all approved RAM, MEMORY_WRITE only RAM0 08800..0FBFF. The whole
range is checked first.

## Keyboard and terminal

- Modes: 0 raw UART, 1 framed keyboard, 2 framed terminal. A mode change clears keys,
  output and retry state, the same mode keeps them. Reset selects 0.
- A key is ASCII plus a PC scan code, with ASCII 0 for extended keys. The queue holds
  fifteen. There are no modifier or release events.
- KEYBOARD_EVENT reserves `FF 53` for [Ctrl+Alt+Del](../firmware/8088-mainboard/docs/bios-api.md#warm-boot).
  It bypasses the key queue. The BIOS acknowledges it before restarting and
  accepts an immediate retry with the same sequence without restarting twice.
  The monitor ignores the chord. A warm boot keeps the mode and disk mount.
- TERMINAL_POLL requires mode 2 and returns up to 64 output bytes unchanged.
- Detaching does not stop the OS.

## IRQ test

IRQ_TEST requires a PIC and a counting PIT. It waits for eight IRQ0 interrupts at
divisor 65536 and restores the runtime. Result 0 is PASS, 1 TIMEOUT. Allow 15 seconds.

## UART floppy

The host selects the [drive geometry](../firmware/8088-mainboard/docs/bios-api.md#int-13h--virtual-floppy)
from the raw image length. All sectors are 512 bytes.

| Format byte | Image | Sector count |
| --- | --- | --- |
| 0 or omitted | 1.44 MB | 2880 |
| 1 | 360 KB | 720 |
| 2 | 720 KB | 1440 |

For 1.44 MB, `boardctl` retains the empty or single-byte mount used by older
BIOS versions. Smaller images require the two-byte form, which those versions
reject. Invalid access or format values leave the previous mount unchanged.

**Mount and boot.** DISK_MOUNT requires the idle monitor. The mode, read-only without a
payload or with 0, writable with 1, stays until Reset. DISK_BOOT also requires mode 2,
a verified timer and consecutive RAM starting at RAM0. A gap between banks returns
status 18. On success the BIOS replies before loading sector 0 and enters it with DL=0.
UART provides drive A only and does not change the microSD drives.

**DISK_POLL** has no side effects. `pending` is 0 idle, 1 read, 2 write.

**Read:** send DISK_DATA chunks of up to 120 bytes at the reported `received` offset.
A nonzero error byte ends the request with INT 13h error 80h.

**Write:** fetch 512 bytes with DISK_WRITE_DATA, each reply has min(120, 512-offset)
bytes. Store and verify the sector, then send DISK_WRITE_ACK with 00h, 03h for a
protected image or 20h for a failure.

A wrong ID, gap, empty chunk or conflicting duplicate returns 18. Exact retries of the
last chunk or ACK succeed even after the next request has started. Requests time out
after about ten seconds.

boardctl locks a writable image and syncs each sector before the ACK. An interrupted
multi-sector update can still damage the filesystem.

## EEPROM service

1. BIOS_FLASHER_MODE stops interrupts, copies the updater to RAM0 and replies from it.
2. BIOS_WRITE and BIOS_READ use physical addresses F8000..FFFFF. Each write is read
   back. SW1 must permit writing.
3. RESET restarts the board. It is blocked after an incomplete write.

BIOS_WRITE accepts blocks in order from F8000, any other block returns 18 and changes
nothing. An exact repeat of the last block returns its status. With a new sequence a
failed block is written again, and a complete image can be replaced from F8000.

The EEPROM commands of boardctl probe frame versions 2 and 1 and keep the one that
answers. All other commands use version 2.
