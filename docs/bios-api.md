# BIOS software-interrupt API

PC-style services and board extensions, board API revision 1.

## Conventions

- Calls preserve all registers and caller flags except the documented outputs.
  They may enable verified IRQs while they run.
- Unsupported functions return CF=1/AH=86h.
- Keep IF enabled and call the BIOS regularly: UART frames, disk requests and the
  Smart IO keyboard are served inside BIOS calls.
- Do not reprogram the PIC, PIT or UART or replace the hardware IRQ vectors.
- INT 1Ch hooks must be short and must not call the UART services.

## Memory

OS boot moves the BIOS state to the upper 32 KiB of usable RAM. INT 12h and BDA
0040:0013 exclude it: 256 KiB installed leaves 224 KiB. The BIOS segment is stored at
physical 04F0, zero before boot, with signature B105h at 04F2.

| BIOS-bank offsets | Purpose |
| --- | --- |
| 8000..81FF | Timer/UART state, disk metadata, RX ring |
| 8200..82FF | Exact disk-block retry cache, addresses of cached sectors, hard disk table |
| 8300..84FF | Disk sector buffer |
| 8500..86FF | Monitor buffers and diagnostic state |
| 8700..87FF | LCD/console/transport state |
| 8800..E7FF | Monitor scratch, write-through sector cache after microSD boot |
| E800..F7FF | Monitor scratch, copy of the text page and sector cache flags after OS boot |
| F800..FBFF | Monitor scratch, debugger frame and private stack after OS boot |
| FC00..FFFF | BIOS stack reservation |

F000:FFFE holds the model byte FEh of the PC/XT, F000:FFF5 the BIOS date as MM/DD/YY.

## PC/XT interrupts

| INT | Function |
| --- | --- |
| 01h, 02h | F7 single step, NMI for the [debugger](#smart-io-debugger) |
| 08h | IRQ0 timer, 18.2065 Hz (divisor 65536). Updates the BDA clock and calls INT 1Ch |
| 09h, 0Dh, 0Eh | Smart IO keyboard on IRQ1, IRQ5 or IRQ6 |
| 0Ch | IRQ4 UART receive |
| 0Fh | Spurious IRQ7 |
| [10h](#int-10h--text-console) | Text and graphics |
| 11h | Equipment word, after boot 0261h with Smart IO or 0221h with UART: drives, 80×25 color text, COM1. INT 12h reports the RAM |
| 12h | AX=conventional RAM in KiB |
| [13h](#int-13h--virtual-floppy) | Virtual floppies and [hard disk C](#hard-disk-c) |
| [14h](#int-14h--serialterminal) | UART |
| [15h](#int-15h--system-configuration) | AH=C0h returns the ROM configuration table |
| [16h](#int-16h--keyboard) | Keyboard |
| 17h | There is no printer port. Returns AH=01h, timeout |
| 19h | Boot drive A, or hard disk C if A is empty, at 0000:7C00 with DL=0 or 80h, DS=ES=SS=0, SP=7C00, IF=1 |
| [1Ah](#int-1ah--clock) | BIOS ticks and Smart IO UTC clock |
| 1Bh, 1Ch | Ctrl+Break and timer hooks |
| 1Eh | Pointer to the diskette parameters of drive A, set by INT 19h |
| 41h | Pointer to the parameters of [hard disk C](#hard-disk-c), set by INT 19h |
| [60h](#int-60h--board-services) | Board services |

## INT 1Ah — Clock

| AH | Operation |
| --- | --- |
| 00h | Read CX:DX ticks since midnight and AL rollovers, then clear the rollovers |
| 01h | Set CX:DX below 1800B0h and clear the rollovers |
| 02h | Read UTC time in packed BCD. CH hours, CL minutes, DH seconds, DL zero |
| 04h | Read UTC date in packed BCD. CH century, CL year, DH month, DL day |

CF is clear on success. RTC reads return AH=0 on success and CF=1, AH=86h
without a synchronized Smart IO clock, during INT 1Ch or on a transfer error.
AH=03h and 05h are unsupported. The ESP32 owns the UTC clock.

Before entering the boot sector the BIOS initializes the tick counter from the
same UTC snapshot. Only a pending synchronization triggers retries, up to ten
requests about 250 ms apart. If no time was available, the first successful RTC
read can still initialize the ticks. Setting the ticks explicitly prevents this
until the next boot. [QNX](../software/qnx/README.md) runs IRQ0 at 20 Hz,
and BIOS timeouts follow it.

## Warm boot

With a boot drive available, **Ctrl+Alt+Del** reloads sector zero without the
RAM test or setup prompt. The microSD selections, access modes, UART disk
session and BIOS ticks survive. A synchronized RTC refreshes the ticks at
boot. The BIOS rebuilds the interrupt vectors, clears the keyboard queue
and resets the PIC, PIT and text display. INT 19h reloads the boot sector
without rebuilding the interrupt vectors. Unsaved work is lost.

On microSD, **Ctrl+Alt+Del** and INT 19h use the current image in A. Only an
empty A allows booting from C. If both drives are empty or Smart IO reports
the selected image missing, the BIOS returns to POST. Press **F2** or **Del**
to select an image in BIOS Setup.

The BIOS must poll the keyboard or the framed UART to receive the request.
INT 16h/AH=01h and 11h keep polling Smart IO even when the program leaves a
key unread or the keyboard queue is full. The BIOS finishes the current call,
including any disk transfer, or restarts while waiting in INT 16h. A program that
never returns to these services can still require the physical Reset button.

If the BIOS cannot read sector zero or its signature is invalid during a warm
boot, it shows `BOOT FAILED` on the display, over UART and on the optional LCD.
Press **Ctrl+Alt+Del** to retry.

Software can set the [BIOS warm boot flag](https://stanislavs.org/helppc/bios_data_area.html)
by writing 1234h to 0040:0072 and then jump to FFFF:0000. The ROM checks
for a relocated BIOS with a mounted boot drive and consumes the flag. Without
a valid session the reset vector runs POST.

## INT 10h — text console

| AL on entry to AH=00h | Page | AX returned by AH=0Fh | Bytes in BDA 044Ch |
| --- | --- | --- | --- |
| 00h, 01h | 40×25 text, 8×8 glyphs | 2800h, 2801h | 2000 |
| 02h, 03h | 80×25 text, 4×8 glyphs | 5002h, 5003h | 4000 |
| 04h | 320×200 four-color CGA | 2804h | 16384 |
| 13h | 320×200 indexed color | 2813h | 64000 |

BDA 0449h, 044Ah, 044Ch, 0450h, 0460h, 0466h and 0484h hold mode, columns, page size,
cursor, cursor shape, CGA colors and last row. Disk boot selects 80×25. Without Smart
IO only mode 03h is available. There is one display page and no memory at B800:0000.

| AH | Inputs | Result |
| --- | --- | --- |
| 00h | AL=mode above | Select and clear page, home cursor, CF=0 on success. Text modes also clear UART and restore OS status on the LCD. Unavailable modes return CF=1/AH=86h |
| 01h | CX=cursor shape | Keep the shape for AH=03h. CH bits 6..5 = 01 hide the cursor. The display always draws an underline |
| 02h | BH=page 0..7, DH=row, DL=column | Set the cursor of the page. A position outside the page hides the cursor. ANSI positioning on UART |
| 03h | BH=page 0..7 | DX=cursor, CX=shape |
| 04h | none | AH=0, the light pen is not triggered |
| 05h | AL=0 | Select the only display page. Other pages return CF=1/AH=86h |
| 06h | AL=rows, BH=attribute, CH,CL=top left, DH,DL=bottom right | Scroll the window up and fill the new rows with spaces in BH. AL=0 clears the window |
| 07h | same as 06h | Scroll the window down |
| 08h | BH=0 | AL=character, AH=attribute at the cursor. Text modes after OS boot, otherwise CF=1/AH=86h |
| 09h | BH=0, AL=CP437, BL=attribute, CX=count | Requires a display in text mode. Repeat without moving cursor, clipped at page end. Low nibble foreground, high nibble background. UART omits color and control glyphs |
| 0Ah | BH=0, AL=CP437, CX=count | As 09h, but each cell keeps its attribute |
| 0Eh | AL=character | Teletype output with CR, LF, BS and BEL. Each cell keeps its attribute. A row scrolled in at the bottom takes the attribute at the cursor |
| 0Fh | none | AL=mode, AH=columns, BH=0 |
| 13h | BH=0, AL=0..3, BL=attribute, CX=length, DH=row, DL=column, ES:BP=string | Write a string. AL bit 0 moves the cursor. With bit 1 an attribute follows each character, except CR, LF, BS and BEL |

- Text calls other than AH=00h return the caller's flags on success.
- EGA, MCGA and VGA calls (AH=10h..12h, 1Ah..1Ch) are unsupported.
- UART mirrors text, but scrolls only full-width windows.
- AH=08h reads a copy in BIOS RAM. After a lost link it can differ from the panel.
- The LCD keeps its own cursor and is reached through INT 60h.

### Smart IO graphics

Both modes are 320×200. The page and the palette are in ESP32 RAM, A0000h and B8000h
are not populated.

| INT 10h | Inputs | Action |
| --- | --- | --- |
| AX=0004h or 0013h | Smart IO video session | Clear page and select graphics. Unsupported modes return CF=1 |
| AH=0Bh | Mode 4, BH=0, BL=background (bits 0..3) and intensity (bit 4) | Change background and intensity |
| AH=0Bh | Mode 4, BH other than 0, BL=0 or 1 | Select green/red/brown or cyan/magenta/white |
| AH=0Ch | Mode 4, CX=x, DX=y, AL=color 0..3, bit 7 for XOR | Write one pixel |
| AH=80h | DS:SI=source, CX=1..256, DX=byte offset | Board extension to copy pixels or DAC bytes |
| AH=81h | Mode 13h, DS:SI=source, CX=1..320 bytes per row, BX=1..200 rows, DI=source stride, DX=byte offset | Board extension to copy a rectangle. Destination rows are 320 bytes apart |
| AH=81h | Mode 4, the same with CX=1..80 and DX=y*80+(x>>2) | Copy a rectangle of packed pixels to consecutive scan lines |
| AX=0003h or 0001h | | Return to the negotiated text console |

- **Source:** must lie above 04FFh in conventional RAM without a segment wrap.
  Ranges are checked before the transfer.
- **Mode 13h:** pixel (x,y) is at `y*320+x`. FA00h..FCFFh hold 256 RGB triplets, six
  bits per component, initially black. Teletype goes to UART only.
- **Mode 04h:** four pixels per byte, leftmost in bits 7..6. AH=80h uses the CGA
  interlace, `(y & 1)*8192 + (y >> 1)*80 + (x >> 2)`. AH=81h does not. Cursor
  position and teletype work, with ink in BL. Initial colors are cyan, magenta and white.
- AH=06h..0Ah, 0Dh and 13h are unsupported in graphics. In text AH=0Bh only updates 0466h.
- Interrupts are off for one [packet](smart-io-module.md#rectangle-packets)
  of AH=81h at a time.

After a lost link INT 16h polling reconnects. Text modes come back with width and
cursor, graphics return to the last text mode. Missing output is not repeated.

## INT 13h — virtual floppy

Smart IO provides drives A (`DL=0`) and B (`DL=1`), UART provides A only. Each
drive uses the exact raw file length to select its geometry, even on disks
without a DOS BPB. Both heads use 512-byte sectors.

| Image | Bytes | Cylinders | Sectors per track | AH=08h CX | BL |
| --- | ---: | ---: | ---: | --- | --- |
| 360 KB | 368,640 | 40 | 9 | 2709h | 1 |
| 720 KB | 737,280 | 80 | 9 | 4F09h | 3 |
| 1.44 MB | 1,474,560 | 80 | 18 | 4F12h | 4 |

The [drive type codes](https://fd.lod.bz/rbil/interrup/bios/1308.html) follow
the selected medium. An empty Smart IO slot reports the 1.44 MB drive parameters.

| AH | Inputs | Result |
| --- | --- | --- |
| 00h | DL=drive | Reset status on installed drive |
| 01h | DL=drive | Last status for this drive |
| 02h | DL=drive, AL=1..18, CH=cylinder, CL=sector, DH=head, ES:BX=buffer | Read sectors, AL=count on success |
| 03h | Same inputs as read | Write sectors, CF=1 and AH=03h on a protected image |
| 04h | Inputs as for 02h without ES:BX | Verify that the sectors can be read, AL=count on success. Sectors in the BIOS cache are not read again |
| 05h | DL=drive, CH=cylinder, DH=head, ES:BX=four bytes for each sector: cylinder, head, sector, 2 | Format a track. Every sector is filled with the byte at offset 8 of the INT 1Eh table |
| 08h | DL=drive | CH=last cylinder, CL=sectors per track, DH=1, DL=installed drive count, BL=type, ES:DI=diskette parameters |
| 15h | DL=drive | AH=2 floppy with a change line on Smart IO, AH=1 without one on UART |
| 16h | DL=drive | Change line status |

| Error | Meaning |
| --- | --- |
| 01h | Unsupported function |
| 03h | Write protected |
| 04h | Invalid CHS or count, track layout of another disk size |
| 06h | Disk changed |
| 09h | Buffer wraps 64 KiB, starts below 0500h or ends above conventional RAM |
| 20h | Write failure |
| 80h | Drive missing, empty or unavailable, timeout |

Transfers work only after OS boot and may cross tracks. The BIOS checks the
whole range before transferring any sectors. INT 19h sets INT 1Eh from A.
Replacing that vector in DOS leaves the BIOS geometry of each drive intact.

Formatting keeps the size of the image. As on the PC/XT, the sector count comes from
offset 4 of the INT 1Eh table and AL is ignored. It has to match the image, as does the
sector list, in any order. AH=17h and 18h are unsupported.

AH=16h follows the PC/AT:

| CF | AH | Meaning |
| --- | --- | --- |
| 0 | 00h | Same disk |
| 1 | 06h | Another disk since the last call |
| 1 | 80h | No disk in the drive |
| 1 | 01h | Invalid drive number |

Selecting, ejecting or inserting an image is a change, a new access mode is not. Each
change is reported once, by AH=16h or by the next transfer, which fails with 06h.

### Hard disk C

`DL=80h` is the image selected for C on the [card](../firmware/smart-io-module/README.md#hard-disk-c).
The number of hard disks, 0 or 1, is at 0040:0075, the last status at 0040:0074. A boot
over UART has no hard disk.

| AH | Inputs | Result |
| --- | --- | --- |
| 00h, 09h, 0Ch, 0Dh, 10h, 11h, 14h | DL=80h | No operation, AH=0 |
| 01h | DL=80h | Last status |
| 02h, 03h, 04h | DL=80h, AL=1..128, CH=cylinder, CL=sector with cylinder bits 9..8 in bits 7..6, DH=head, ES:BX=buffer | Read, write or verify. Verify reads every sector on the card |
| 08h | DL=80h | CX=last cylinder and sectors per track, DH=last head, DL=1 |
| 15h | DL=80h | AH=3, CX:DX=number of sectors |

The geometry is 16 heads and 63 sectors per track. An image from another computer has the
geometry in which the addresses of its partition table agree with their sector numbers. If
none fits, or several unusual ones do, the disk is read-only with 16 heads and 63 sectors.
A partition that ends inside a cylinder can end the file there, sectors after it return 80h.
As on the PC/XT, AH=08h leaves out the last cylinder, which programs can still access.
Other functions, including formatting a track, return 01h.

### Sector cache

The BIOS caches 48 microSD sectors, FIFO, with a second round for FAT and root
directory sectors. On C these are the first 608 sectors. Writes enter the cache after confirmation. A failed transaction,
boot or image change empties it. Do not change the image file or the card while mounted.

### Packed reads

All microSD sector reads use operation 0Bh for A and C and 08h for B of the
[disk protocol](smart-io-module.md#disk-protocol): 512 bytes plus CRC.

- The 8088 alternates 50h and 51h. Reply bit 0 is 1 and 0 respectively.
- A group is one reply with the high bits of seven bytes in bits 1..7, then seven
  replies with the low seven bits of each byte in bits 1..7.
- 73 full groups and a three-byte tail make 588 replies.
- If the last reply has bit 7 clear, the BIOS sends video word 49h in a video session.

## INT 14h — serial/terminal

DX is port 0. Only AX changes.

| AH | Inputs | Outputs |
| --- | --- | --- |
| 00h | AL=E3h, DX=0 | Initialize 9600 8N1, reset FIFO/keys; AH=03h |
| 01h | AL=byte, DX=0 | Transmit, AL retained, AH=line status or timeout |
| 02h | DX=0 | Receive AL, AH=line status or timeout |
| 03h | DX=0 | AH=line status, AL=modem status |

AH bit 7 reports a timeout. In terminal mode output goes through a 64-byte queue and
AH is 60h on success, 80h on timeout. Raw receive is unavailable in framed modes. In
keyboard-only mode boardctl does not show output.

On Rev. 2, U7 decodes A7..A5 and the UART uses A2..A0. Ports 2F0h..2F7h therefore
mirror COM1. During boot, MS-DOS 3.31 IO.SYS writes FFh to 2F2h..2F7h. On entry
to a BIOS service or IRQ4, the ROM checks for LCR=FFh and all five MCR bits set.
It restores 8N1, external I/O and the one-byte receive trigger without changing
the divisor or interrupt enables. The original write to 2F2h can clear bytes
already in the hardware FIFOs. If a request is lost, `boardctl` retries with
the same sequence number. Other direct UART programming remains unsupported.

## INT 15h — system configuration

AH=C0h returns CF=0, AH=00h and ES:BX=F000:E6F5. AL is preserved. The table
stays at this address across disk boots. All other functions return CF=1 and
AH=86h with ES:BX unchanged.

| Offset | Value | Meaning |
| --- | --- | --- |
| 00h | 0008h (word) | Number of bytes after this word |
| 02h | FEh | PC/XT model, also at F000:FFFE |
| 03h | 00h | Submodel |
| 04h | 00h | Initial BIOS revision for this interface |
| 05h..09h | All zero | No optional features advertised |

Use INT 11h and INT 12h for installed equipment and conventional memory.

## INT 16h — keyboard

| AH | Result |
| --- | --- |
| 00h | Wait/consume; AL=ASCII, AH=PC-style scan |
| 01h | Peek; ZF=1 empty (AX unchanged), otherwise ZF=0 and AX=key |
| 02h | AL=modifiers from BDA 0417h, AH=0 |
| 05h | Store CX as a key. AL=0 stored, 1 ring full, AH=0 |
| 10h | As 00h with all codes of an enhanced keyboard |
| 11h | As 01h with all codes of an enhanced keyboard |
| 12h | AL as in 02h, AH=left and right Ctrl/Alt and held toggle keys |
| 80h | Graphics only. AX bits 0..4 report Right, Left, Down, Up and F1 held on the BLE keyboard. In mode 13h either Shift key also sets bit 4. CF=0 on success. Leaves queued presses intact. Held keys then stop repeating until the mode changes to text |

- Only AH=01h and 11h change ZF.
- AH=00h and 01h return the codes of an 83-key keyboard. They skip other keys, such as
  F11, F12 and Ctrl+Up, and return AL=0 for gray navigation keys. 10h and 11h return
  AL=E0h for them.

| Bit | AL of 02h and 12h | AH of 12h |
| --- | --- | --- |
| 0 | Right Shift held | Left Ctrl held |
| 1 | Left Shift held | Left Alt held |
| 2 | Either Ctrl held | Right Ctrl held |
| 3 | Either Alt held | Right Alt held |
| 4 | Scroll Lock on | Scroll Lock held |
| 5 | Num Lock on | Num Lock held |
| 6 | Caps Lock on | Caps Lock held |
| 7 | Insert on | 0 |

BDA 0417h, 0418h and 0496h hold the same state as of the last keyboard call. UART keys
have no modifiers.

- **Ctrl+Break** empties the queue, sets bit 7 of BDA 0471h, calls INT 1Bh and stores a
  zero word, at the next keyboard call.
- **Key repeat:** after OS boot, a held key repeats after 500 ms, up to ten times
  a second. The BIOS drops a repeat while the queue holds an unread key, so a slow
  program stops soon after the release. UART keys repeat as on the host.
- **Ctrl+Alt+Del** requests a [warm boot](#warm-boot). The chord is ignored in
  setup. INT 16h/AH=05h can only enqueue a key.
- **Not supported:** Pause, Print Screen, SysRq, INT 15h/AH=4Fh,
  scan codes at port 60h, setting the lock state through 0417h.
- **Queue:** the BDA ring holds fifteen keys from UART and Smart IO. 0480h and 0482h give
  its limits.
- **Raw UART:** bytes 01h..7Fh become keys, NUL and bytes with bit 7 are dropped.
  boardctl translates ANSI sequences, the BIOS does not.

### Smart IO key payloads

The BIOS alternates 60h and 61h. Reply bit 7 matches command bit 0, bits 0..6 carry
one payload. 00h..04h are statuses.

| Payload | Meaning |
| --- | --- |
| 05h, 06h, 07h, 0Ah | Up, Down, Left, Right |
| 0Bh, 0Ch, 0Eh, 0Fh | Home, End, Page Up, Page Down |
| 10h, 11h | Insert, Delete |
| 12h..19h, 1Dh, 1Eh | F1..F8, F9, F10 |
| 08h, 09h, 0Dh, 1Bh, 20h..7Eh | The same ASCII code. The BIOS adds the scan code |
| 1Ah | Modifiers, followed by a 16-bit value |
| 1Ch | Any other key, followed by its 16-bit INT 16h/AH=10h code |
| 1Fh | F12 |

A 16-bit value takes three payloads: 20h plus bits 15..12, 11..6 and 5..0. Any payload
outside 20h..5Fh ends an incomplete record. A repeat of a held key is always a 1Ch
record with bit 4 set in the first of the three. Key 0000h is Ctrl+Break. Key 53FFh
is Ctrl+Alt+Del, captured at key press and never repeated. The modifier value
is BDA 0417h in the low byte and 0418h in the high byte, with right Ctrl and right Alt
in bits 2 and 3. A session starts with all modifiers off. Modifier changes go ahead of
waiting keys.

### Smart IO keyboard notifications

Idle status 04h offers interrupts in F1h and F5h sessions.

| OUT | IN | Action |
| --- | --- | --- |
| F7h | D7h | Hold a test request on U2 QE until the next command |
| F9h | D9h | Wait for input, then hold QE high until the next command |

Both commands follow an idle reply and restart polling at 60h. The BIOS uses F7h to
find exactly one new request on IR1, IR5 or IR6 and tests the interrupt before it uses
F9h. If that fails, it polls for the rest of the session. The ISR only sets a flag.
Keys stay on the module, so other commands can interrupt the wait. The BIOS also polls
after four ticks or 192 checks.

### Smart IO debugger

Video word 4Ah enables F12 after OS boot, the end of the session disables it. F12
pulses NMI through D4 and leaves payload 1Fh pending, which covers a missing D4. A break
inside the ROM waits for the call to return or for an idle INT 16h/AH=00h.
The program needs a valid stack and the BIOS NMI vector.

| OUT | IN | Action |
| --- | --- | --- |
| FBh | DBh | Begin or restart a frame. Save guest page and switch input queues on first entry |
| 2xh, 3yh | Bxh, Cyh | High and low nibbles of one byte |
| FAh | DAh | Display the complete 133-byte frame |
| 60h, 61h | Tagged key | Poll the private queue, starting with 60h after FAh. Idle is 00h |
| FDh | DDh | Restore guest page and keyboard queue. Resume ordinary polling at 60h |

| Bytes | Content |
| --- | --- |
| 0–27 | ES, DS, DI, SI, DX, CX, BX, AX, BP, IP, CS, FLAGS, SP, SS |
| 28 | Bits 0–1 select DS:SI, SS:SP, CS:IP or ES:DI. Bit 2 restart question, 3 no stepping, 4 keyboard wait, 5 trace trap, 6 **Restart** selected |
| 29 | Address edit position from 1, or 0 |
| 30–33 | Viewer segment, then offset |
| 34–132 | Eleven rows of a validity mask (bit 0 first) and eight bytes: CS:IP, then ten from the viewer address |

F7 borrows INT 1, sets TF and clears IF for one instruction. The program resumes if the
link fails, and the module restores the page after five seconds without traffic. The
BDA clock runs during a break, INT 1Ch hooks do not.

## INT 60h — board services

Success clears CF. Failure sets CF=1/AH=86h, except for 09h and 0Bh.

| AH | Inputs | Outputs/operation |
| --- | --- | --- |
| 00h | none | AX=1, BX=B105h, CH=4 rows, CL=20 columns, DX=01FFh capabilities |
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
| 0Bh | AL=operation, BX=argument of operations 1 and 5, ES:DI=buffer | Transfer one [Smart IO record](#smart-io-requests) |

- LCD rows are 0..3, columns 0..19. The LCD cannot be detected.
- Capabilities: bit 0 text console, 1 UART, 2 keyboard, 3 LCD, 4 host sharing, 5 time,
  6 block output, 7 console query, 8 Smart IO requests.
- Runtime flags: bit 0 verified timer, bit 1 verified UART IRQ.
- The tick counter is independent of INT 1Ah and wraps at 2^32. AH=08h rounds up to
  whole ticks.
- After a partial AH=09h continue at SI+AX.

### Smart IO requests

AH=0Bh sends one request to the module and waits for the answer. Programs must not
access port C0h themselves.

| AL | Buffer at ES:DI | Operation |
| --- | --- | --- |
| 01h | Read 273 bytes | Image count and 16 names of 17 bytes. BX=0 for floppies, 1 for hard disks, plus 16 for every page after the first. An empty page returns AH=03h |
| 05h | Read 36 bytes | BX=0000h queries A and B. BX=0200h queries C. Other values change A or B |
| 0Ch | Read 64 bytes | Wi-Fi and OTA status |
| 0Dh | Write 98 bytes | Wi-Fi, OTA or image command |
| 0Eh | Read 409 bytes | Networks found by the last scan, consumed by reading |
| 0Fh | Read 12 bytes | UTC time, date and ticks from one sample. Leaves BIOS ticks unchanged |

- For **AL=05h**, set BH=0 for A or 1 for B. BL=10h..1Fh selects an image from the page
  read last, 20h sets read-only, 30h sets read/write and 40h ejects. Flush buffers and close
  files on the disk first. The reply contains the mode and name of A, then B.
  BX=0200h returns the current C record twice to keep the 36-byte buffer layout.
  Requests to change C return CF=1 and AH=86h.
- **Records:** see the [disk](smart-io-module.md#disk-protocol) and
  [network](smart-io-module.md#wi-fi-and-ota-protocol) protocols and
  [image commands](smart-io-module.md#new-images). Erase the password in your
  buffer after the call.
- **Errors:** CF=1, the buffer is unchanged, AH is the module status 01h..0Fh, 80h for
  no valid answer or 86h for an invalid call. After 80h read the state again, the change
  may have been applied.

## SDK

Include [`bios_api.inc`](../firmware/8088-mainboard/lib/bios_api.inc) with
`nasm -I firmware/8088-mainboard/lib/` from the repository root. A HOME8088 program:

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
