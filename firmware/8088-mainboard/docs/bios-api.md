# BIOS software-interrupt API

The BIOS provides PC-style services and board extensions on the revision-2 8088.
Board API revision is 1; UART protocol revision is 2.0. These are separate APIs.
Applications are COM files loaded by the OS. ROM has no application registry,
upload service, shared application stack, or RETF-to-menu launch contract.

## Execution and memory

RAM0 is required for IVT/BDA and OS boot. The ROM monitor and EEPROM updater
can use another working bank without software interrupts. OS boot requires a
verified timer and reserves the upper 32 KiB of contiguous RAM from physical zero.
BDA 0040:0013 and INT 12h exclude this reservation. Later banks beyond a hole are
not conventional memory. With 256 KiB contiguous RAM, DOS/native OS sees 224 KiB.

The BIOS bank segment is stored at physical 04F0, signature B105h at 04F2. All
persistent state and IRQ access is independent of caller DS/ES/SS. Before boot,
the selected working bank holds the same offsets without relocation. A read-only
BDA signature probe selects the monitor-only fallback when RAM0 is absent.

| BIOS-bank offsets | Purpose |
| --- | --- |
| 8000..81FF | Timer/UART state, disk metadata, RX ring |
| 8200..82FF | Exact disk-block retry cache |
| 8300..84FF | Disk sector buffer |
| 8500..86FF | Monitor buffers and diagnostic state |
| 8700..87FF | LCD/console/transport state |
| 8800..F7FF | Monitor scratch, write-through sector cache after microSD boot |
| F800..FBFF | Monitor scratch, debugger frame and private stack after OS boot |
| FC00..FFFF | BIOS stack reservation |

The IVT and standard BDA remain at physical zero after relocation. COM memory,
PSP, entry registers, stack and INT 20h termination belong to the OS; see the
[OS contract](../../../software/home8088/README.md). No BIOS routine implements DOS INT 21h.

Unless specified, software INT services preserve AX/BX/CX/DX/SI/DI/BP/DS/ES
and caller flags. They use IRET, clear DF internally and may enable verified IRQs
while servicing calls, restoring caller IF/DF on return. Unsupported board/API
functions return CF=1/AH=86h. Caller buffers must remain valid; there is no memory
isolation. Keep IF enabled for background timer/UART service.

## PC/XT interrupts

| INT | Functions |
| --- | --- |
| 01h | Single-step trap, temporarily borrowed by F7 |
| 02h | NMI debugger after OS handoff, IRET in monitor and SRAM flasher |
| 08h | Hardware timer ISR: monotonic ticks, BDA time and INT 1Ch hook |
| 0Ch | UART IRQ4 ISR: bounded RX FIFO drain into private ring |
| 0Dh, 0Eh | Optional Smart IO keyboard IRQ5 or IRQ6 notification |
| 0Fh | Spurious IRQ7 return, IR7 remains masked |
| 10h | OS text console and Smart IO graphics, below |
| 11h | Equipment word from BDA; one floppy after boot |
| 12h | AX = conventional RAM in KiB |
| 13h | Virtual floppy with mount-controlled sector writes, below |
| 14h | UART/terminal, below |
| 16h | Keyboard queue, below |
| 19h | Boot mounted floppy at 0000:7C00; does not return |
| 1Ah | AH=00h read PC time; AH=01h set PC time |
| 1Ch | Timer hook, initially IRET |
| 60h | Board/LCD/time extensions, below |

IRQ0 uses PIT channel 0 divisor 65536, approximately 18.2065 Hz. INT 1Ah/AH=00h
returns CX:DX ticks since midnight and AL rollover count, clearing the count.
AH=01h sets CX:DX below 1800B0h and clears rollover. Both clear CF; invalid
functions/ranges return CF=1/AH=86h. BDA 0040:006C stores the clock and 0070
rollovers. Setting PC time does not change the monotonic INT 60h clock. No RTC
or retained date is provided.

Hardware ISRs preserve registers and never parse frames or write LCD. INT 1Ch
hooks must remain short and must not reenter cooperative UART processing.
Programs must not reprogram BIOS-owned PIC/PIT/UART or IVT hardware-IRQ entries.

The [QNX 2.21 kernel adapter](../../../software/qnx/README.md#adapter-and-limits)
is an exception. It sets PIT channel 0 to 20 Hz and calls the saved ROM
IRQ0 handler to advance BIOS ticks and acknowledge the PIC. BIOS timeouts
then follow the 20 Hz clock. Applications should use QNX time services.

### INT 10h — OS text console

Mode 3 has a logical 80×25 page zero. After reading the boot sector the
BIOS negotiates F0h/4Bh and F5h/D5h with optional Smart IO at C0h.
If supported, mode 1 provides a 40×30 page with 8×8 CP437 characters.
The ESP32 holds character and attribute memory. BDA 0449h, 044Ah, 044Ch,
0450h and 0484h reflect the logical mode, columns, page size, cursor and
last row. UART remains a text mirror with its own terminal wrapping.
There is no B800:0000 memory or full CGA emulation.
LCD is a separate board display and shows OS/disk status by default.

| AH | Inputs | Result |
| --- | --- | --- |
| 00h | AL=3, also AL=1 in TFT mode | Clear/home selected console and UART, restore LCD OS status, keep negotiated size |
| 01h | cursor shape | CH bit 5 hides the TFT underline cursor, shape fixed |
| 02h | BH=0, DH=row, DL=column | Set cursor within page, ANSI positioning on UART |
| 03h | page zero | DX=logical cursor, CX=0607h |
| 09h | BH=0, AL=CP437, BL=attribute, CX=count | TFT mode only. Repeat without moving cursor, clipped at page end. Low nibble foreground, high nibble background. UART omits color and control glyphs |
| 0Eh | AL=character | Teletype output, track CR/LF/BS/wrap, scroll at bottom |
| 0Fh | none | AX=5003h, 2801h, 2804h or 2813h, BH=0 |

### Smart IO graphics

Mode 04h uses a 320×200 four-color page centered on the TFT with 20 black
lines above and below. BDA 0449h, 044Ch and 0484h report mode 4, page size
4000h and last character row 24. The 16 KiB page lives on the ESP32.
Mode 13h uses the same geometry with 256 indexed colors. BDA 0449h
reports 13h and 044Ch reports FA00h bytes. The ESP32 owns the page
and DAC. Both A0000h and B8000h remain unpopulated.
See the [module wiring](../../../docs/smart-io-module.md#graphics).

| INT 10h | Inputs | Action |
| --- | --- | --- |
| AX=0004h or 0013h | Updated TFT firmware required | Clear page and select graphics. Unsupported modes return CF=1 |
| AH=0Bh | Mode 4, BH=0, BL=background (bits 0..3) and intensity (bit 4) | Change background and intensity |
| AH=0Bh | Mode 4, BH=1, BL=0 or 1 | Select green/red/brown or cyan/magenta/white |
| AH=0Ch | Mode 4, BH=0, CX=x, DX=y, AL=color 0..3, bit 7 for XOR | Write one pixel |
| AH=80h | DS:SI=source, CX=1..256, DX=byte offset | Board extension to copy pixels or DAC bytes |
| AX=0003h or 0001h | | Return to the negotiated text console |

Graphics calls above clear CF on success. Invalid ranges return CF=1/AH=86h
before transferring any data. A lost link can leave a partial update.
The source must fit in conventional RAM above 04FFh without segment wrap.
In mode 13h, pixel (x,y) has byte offset `y*320+x`. Offsets FA00h..FCFFh
hold the 256 red, green, blue triplets, six bits per component, initially
black. Teletype output goes to UART only. The BIOS does not advertise a
hardware VGA adapter or implement VGA port access.

Mode 13h entry negotiates [burst writes](../../../docs/smart-io-module.md#mode-13h-burst-writes)
for AH=80h. The BIOS encodes repeated bytes and the module buffers the
span until commit. A module that supports 13h but declines bursts uses
the original two-strobe encoding. Callers use the same registers and
limits with either firmware.

In mode 4 the offset for pixel (x,y) is `(y & 1)*8192 + (y >> 1)*80 + (x >> 2)`.
Bits 7..6 contain the leftmost pixel. Mode 4 also supports cursor position
and teletype (BL low two bits for ink). Pixel reads and AH=09h in graphics
mode are unsupported. UART carries text only. Return to text before granting
exclusive mailbox ownership to a utility.

During direct C0h ownership (INT 60h/0Bh) the UART continues to carry
output. After a timeout, INT 16h polling reestablishes communication.
The logical dimensions remain stable until reboot. Missing output is
not replayed. See the [wire format](../../smart-io-module/README.md).

Before OS boot the BDA continues to describe the 20×4 LCD (custom mode 7Fh).
The monitor paints its optional 40×30 TFT menu directly through C0h. F2
display selection leaves INT 10h geometry and OS video negotiation unchanged.
Applications use INT 60h LCD functions independently of the UART console.
The supported [Microsoft MS-DOS 2.0 port](../../../software/msdos/README.md) uses this console
through the board's OEM I/O layer. Its Microsoft kernel and COMMAND.COM are
unmodified; programs requiring additional video services need further support.

### INT 13h — virtual floppy

Drive DL=0, 80 cylinders, 2 heads, 18 sectors per track, 512-byte sectors.

| AH | Inputs | Result |
| --- | --- | --- |
| 00h | DL=0 | Reset/status success if mounted |
| 01h | DL=0 | Last disk status |
| 02h | AL=1..18, CH=cylinder, CL=sector, DH=head, ES:BX=buffer | Read sectors; AL=count on success |
| 03h | same CHS/count/buffer as read | Write sectors on a writable mount; otherwise CF=1, AH=03h |
| 08h | DL=0 | CH=79, CL=18, DH=1, DL=1, BL=4 |
| 15h | DL=0 | AH=1 floppy type |

CF clears on success, sets on error. Errors: 01h unsupported, 03h write
protected, 04h invalid CHS/count, 09h invalid buffer, 20h write failure,
80h unavailable/timeout. Reads and writes require OS mode. Buffers may
not wrap a 64-KiB offset, touch IVT/BDA below 0500h,
or extend above conventional RAM. ES:DI disk-parameter tables are not implemented.
Boot selects a boardctl mount or a Smart IO microSD image. Both transports
use bounded waits. For microSD the BIOS requests a writable mount (0Ah).
Only Invalid (56h) or Protected (57h) causes a read-only mount (02h).
The BIOS checks the link CRC before copying a read to the caller. Writes
use [operation 04h](../../../docs/smart-io-module.md#disk-protocol) and
wait for the card to confirm each sector. A transport or checksum failure
returns AH=80h. Keep C0h available while using this drive.
The BIOS stores up to 56 verified sectors in the existing reservation with
FIFO replacement. Writes enter the cache only after confirmation.
Boot and failed disk transactions invalidate the cache. Leave the card
in place and avoid external changes to the mounted file until power-off.
UART reads and writes bypass this cache.

At C0h, directory and mount keep the original two-nibble exchange.
Sector reads try operation 0Bh. Only an explicit Invalid (56h) switches
the drive to operation 03h until cache invalidation. An older BIOS
continues to use 03h. Both formats carry the same 512 bytes and
CRC16/CCITT-FALSE (low byte first).

For 0Bh the 8088 alternates 50h/51h. Reply bit 0 is respectively 1/0,
starting opposite the success status 50h. Each group begins with the
high bits of up to seven bytes in reply bits 1..7, in order. Each
following reply carries the low seven bits of one byte in bits 1..7.
There are 73 full groups and a three-byte tail, 588 replies in total.
Before resuming video-mode keyboard polling, if the final reply has
bit 7 clear, the BIOS sends reserved no-op control 49h (E4h, 99h).
This leaves D5h in the latch, distinct from a 60h keyboard reply.

INT 19h checks the sector signature, then enters 0000:7C00 with
DL=0, DS=ES=SS=0, SP=7C00, DF=0 and IF=1.

## INT 14h — serial/terminal

DX is port index 0, not I/O address 3F8h.

| AH | Inputs | Outputs |
| --- | --- | --- |
| 00h | AL=E3h, DX=0 | Initialize 9600 8N1, reset FIFO/keys; AH=03h |
| 01h | AL=byte, DX=0 | Transmit, AL retained, AH=line status or timeout |
| 02h | DX=0 | Receive AL, AH=line status or timeout |
| 03h | DX=0 | AH=line status, AL=modem status |

Only AX changes on valid calls; flags are preserved. Raw TX/RX poll boundedly;
AH bit 7 reports timeout. Raw RX is unavailable while framed keyboard sharing
owns UART. Verified UART IRQ reception uses the private ring.

In terminal mode 2, TX enters a 64-byte framed-output queue. It processes host
requests while waiting for space; AH=60h success, 80h timeout/detach. Accepted
bytes may still be queued. In keyboard-only mode 1 raw text is not displayed by
boardctl; applications should disable UART animation in that mode.

## INT 16h — keyboard

| AH | Result |
| --- | --- |
| 00h | Wait/consume; AL=ASCII, AH=PC-style scan |
| 01h | Peek; ZF=1 empty (AX unchanged), otherwise ZF=0 and AX=key |
| 02h | AL=0, no modifier tracking |
| 80h | Graphics only. AX bits 0..4 indicate held BLE Right, Left, Down, Up and F1. In mode 13h either Shift key also sets bit 4. CF=0 on success. Leaves queued presses intact |

Only AH=01h changes ZF. The standard BDA ring holds fifteen keys. boardctl
translates ANSI arrows/function keys into scan codes. INT 16h accepts raw
UART bytes 01h..7Fh and supplies ASCII scan codes where known. It discards
NUL and bytes with bit 7 set. Use INT 14h for eight-bit serial input.
The BIOS does not decode raw ANSI sequences.
Both blocking/peek calls process framed transport requests. IRQ4 collects bytes
but does not parse commands. Long computation must call BIOS between slices.

The monitor and AH=00h/01h also poll optional Smart IO at C0h (CS6).
Keep this address free when Smart IO is absent. Detection writes F0h,
expects 4Bh, then requests keyboard input with F1h and expects C2h.
The BIOS alternates 60h/61h and checks bit 7 of each reply against bit 0
of the command. No IRQ, OS driver or wait for module startup is required.
UART and Smart IO share the BDA ring. A pending key takes priority over
reading another Smart IO reply. Navigation and F1–F10 return AL=0 with
the PC scan in AH. Only Up and Down move the menu selection.

### Smart IO keyboard notifications

F1h and F5h sessions can return idle status 04h (84h for command 61h)
to offer interrupts. Older BIOS versions ignore this status. F3h pairing
keeps its existing 04h notice prefix. No IRQ is asserted on a normal poll.

| OUT | IN | Action |
| --- | --- | --- |
| F7h | D7h | Hold a test request on U2 QE until the next command |
| F9h | D9h | Wait for input, then hold QE high until the next command |

Both commands follow an idle reply and restart the next key poll at 60h.
With a verified timer, the BIOS checks for exactly one new masked IR5 or
IR6 request in the PIC IRR after F7h. It unmasks that line and requires
the corresponding interrupt before using F9h. A failed probe falls back to
normal polls for the session. IRQ0 and IRQ4 retain their existing runtime
flag bits. The selected keyboard mode is shown in **Info**.

The ISR sets a wake flag and sends EOI. Only foreground code accesses C0h.
F9h leaves queued keys on the ESP32, so video and disk commands can interrupt
the wait without consuming a key. The next foreground step after an IRQ
requests input. A watchdog polls after four timer ticks or 192 checks,
whichever comes first. The BIOS renegotiates after F0h and releases the
line when INT 60h/AH=0Bh grants exclusive access to a utility.

### Smart IO debugger

The ROM enables F12 in OS video sessions with control 4Ah (E4h, 9Ah).
Older modules acknowledge this as a no-op. F0h and session termination
disarm the feature. F12 requests a single NMI via D4 and leaves a reserved
1Fh key payload pending until the debugger opens. This also covers a missing
D4. That payload never enters the guest keyboard ring.

A break in ROM waits for an API return or an idle INT 16h/AH=00h iteration.
The debugger finishes any outstanding keyboard poll before taking C0h.
It uses the interrupted program's real-mode interrupt frame and switches
to a private stack for the session. UART service and the BDA clock continue,
while calls to the guest INT 1Ch hook are suspended. Programs need a valid
stack, the BIOS NMI vector and the standard BIOS runtime configuration.

| OUT | IN | Action |
| --- | --- | --- |
| FBh | DBh | Begin or restart a frame. Save guest page and switch input queues on first entry |
| 2xh, 3yh | Bxh, Cyh | High and low nibbles of one byte |
| FAh | DAh | Display the complete 133-byte frame |
| 60h, 61h | Tagged key | Poll the private queue, starting with 60h after FAh. Idle is 00h |
| FDh | DDh | Restore guest page and keyboard queue. Resume ordinary polling at 60h |

Bytes 0–27 contain little-endian ES, DS, DI, SI, DX, CX, BX, AX, BP, IP,
CS, FLAGS, pre-interrupt SP and SS. Byte 28 selects DS:SI, SS:SP, CS:IP or
ES:DI in bits 0–1. Bits 2–5 indicate restart confirmation, disabled stepping,
keyboard wait and a trace trap respectively. Byte 29 is zero or the one-based
address edit position. Bytes 30–33 hold segment and offset. Eleven rows
follow, each with a validity mask (bit 0 first) and eight bytes. The first
row starts at CS:IP. The remaining ten start at the viewer address and wrap
the offset within the segment. Only POST-tested RAM banks and ROM are read.

Smart IO initially displays the CPU registers, instruction and flags.
Memory navigation keys select the detailed view on the next complete frame.
In that view Esc redraws the CPU view from the cached frame and returns a
tagged idle reply. Address editing, reset confirmation and Esc from the CPU
view remain BIOS commands.

F7 temporarily installs the INT 1 handler, sets TF and clears IF for one
supported instruction. The trap restores the previous vector and IF before
displaying the next frame. The ROM resumes execution on a transfer timeout
or keyboard disconnect. The module restores the guest page on session
termination or after five seconds without debugger traffic.

## INT 60h — board services

Success clears CF, failure sets CF/AH=86h, except AH=09h uses its own errors.
Other flags/registers are preserved except documented outputs.

| AH | Inputs | Outputs/operation |
| --- | --- | --- |
| 00h | none | AX=1, BX=B105h, CH=4 rows, CL=20 columns, DX=00FFh capabilities |
| 01h | none | Clear LCD/framebuffer/cursor, retain keys |
| 02h | DH=row, DS:SI=ASCIZ | Replace/pad one 20-cell LCD row, retain cursor |
| 03h | AL=glyph 0..7, DS:SI=8 bytes | Load 5×8 LCD CGRAM glyph |
| 04h | DH=row, DL=column, AL=raw byte | Write LCD cell without cursor movement/control parsing |
| 05h | DS:SI=ASCIZ | Print through the LCD text backend |
| 06h | none | AX=0, DX=runtime flags, CX=18 integer rate hint or 0 without timer |
| 07h | none | DX:AX=32-bit monotonic hardware ticks, CF=1/AH=86h unavailable |
| 08h | CX=milliseconds | Wait/pump host; AX=0 hardware, 1 approximate software |
| 09h | DS:SI=buffer, CX=count | AX=accepted bytes, DX=0 success/1 timeout-detach/2 offset wrap; CF=error |
| 0Ah | none | AX=host mode 0/1/2, DX=1 LCD support (not detected presence) |
| 0Bh | BX=5349h, DX=00C0h, AL=1 or 0 | Suspend or resume BIOS polling of Smart IO, registers preserved on success |

Before direct I/O to C0h, use AL=1 to stop BIOS polling and send F2h.
INT 16h remains available for UART events. Call AL=0 on every exit path
to restart discovery. This service controls polling even if the slot is
empty. It has no nesting count. Older ROMs without polling return CF=1,
AH=86h. The API revision and AH=00h capability bits are unchanged.

LCD coordinates are zero based, row 0..3, column 0..19. Strings truncate/pad
rows; glyphs use the low five bits. The fixed-delay write-only LCD driver works
with an absent module; R/W is grounded. LCD calls pump frames between writes.

Capabilities: bit 0 text console, 1 UART, 2 keyboard, 3 LCD extensions, 4 host
sharing, 5 time functions, 6 binary UART block output, 7 console query. Runtime
flags: bit 0 verified timer, bit 1 verified UART RX IRQ.

The monotonic counter wraps modulo 2^32 and pauses in diagnostics/EEPROM mode.
Delay rounds up to whole hardware ticks plus initial phase; zero is immediate.
Without a verified timer, or after a stalled-clock watchdog, waiting uses
approximate CPU work. Applications must inspect availability where exact time
matters. Timer accumulates PIT-clock fractions instead of assuming 18 exact
hardware ticks per second.

Block output preserves DS/SI/CX and other non-output registers; only AX/DX/CF
change. Count zero succeeds. Ending at offset 10000h is allowed; crossing it is
rejected before output. On partial failure retry from SI+AX with remaining
length. Caller memory must be readable; this API provides no isolation.

## SDK

Include `lib/bios_api.inc` with `nasm -I lib/`. Macros only wrap interrupts;
argument setup may itself change registers before the call. A native COM app:

```asm
BITS 16
CPU 8086
ORG 100h
%include "bios_api.inc"
    bios_lcd_clear
    bios_print message
    bios_key_read
    int 20h
message: db 'Hello from OS!', 0
```

Tests execute assembled ROM and native OS code in Unicorn, checking stack,
segment, transport and memory behavior. They do not certify board wiring/timing.
