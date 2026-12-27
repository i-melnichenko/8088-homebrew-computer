; Monitor buffers/state are in RAM_SEGMENT. DS addresses ROM in the normal
; monitor and the executing RAM image in EEPROM mode.
RX_BUFFER             equ 0000h
DECODE_BUFFER         equ 0090h
SCREEN_BUFFER         equ 0120h       ; four fixed-width, 20-byte LCD rows
MONITOR_MAX_PACKET    equ 144
LCD_SESSION           equ 0170h       ; overview session, FFh for other LCD pages
SMART_IRQ             equ 0171h       ; IRQ negotiation, reset on each F0h
SMART_WAKE            equ 0172h       ; Smart IO handler -> foreground
SMART_PROBE_LEFT      equ 0173h       ; passes remaining after the D7h reply
SMART_LINE            equ 0174h       ; claimed PIC mask bit, zero when polling
DBG_PENDING           equ 0175h       ; deferred break at a safe BIOS boundary
RX_COUNT              equ 0176h
RX_DROP               equ 0178h
MENU_SELECTED         equ 0179h
MENU_PAGE             equ 017Ah
MENU_FLAGS            equ 017Bh       ; bit 0: this reply starts OS boot
DBG_BUSY              equ 017Ch
DBG_STEPPING          equ 017Dh
DBG_TIMER             equ 017Eh       ; inside the guest INT 1Ch callback
UI_CHOICE             equ 017Fh       ; confirmation: 0=Cancel, 1=action
MEM_ADDR              equ 0180h
MEM_PHASE             equ 0182h
MEM_ERROR             equ 0183h
MEM_EXPECTED          equ 0184h
MEM_ACTUAL            equ 0185h
MEM_FAIL_ADDR         equ 0186h
MENU_DIRTY            equ 0188h
UI_INK                equ 0189h       ; current text attribute across eight-cell bursts
UI_INK_XOR            equ 018Ah       ; attribute change at each UI_TOGGLE cell
UI_HELP_ROW           equ 018Bh       ; next right-column row, zero when done
UI_HELP_PTR           equ 018Ch       ; next hint line in ROM, or UI_PANE_* for a live pane
UI_HELP_END           equ 018Eh       ; exclusive bottom of pane to repaint
UI_RAM_PERCENT        equ 018Fh       ; total progress across all RAM passes
UI_RAM_PHASE          equ 0190h       ; pass displayed alongside progress
UI_RAM_ERROR          equ 0191h       ; first mismatch already scheduled
DIAG_ITEM             equ 0192h       ; selection in Diagnostics
RAM_RETURN_PAGE       equ 0193h       ; Diagnostics for local tests, main menu for UART
POST_PASSED           equ 0194h       ; consecutive RAM and both IRQ paths verified
WARM_PENDING          equ 0195h       ; restart at a safe foreground boundary
SCREEN_POSITION       equ 0196h
SCREEN_COMMAND        equ 0197h
MEM_OK                equ 0198h       ; uint32 successful byte verifications
MEM_BAD               equ 019Ch       ; uint32 failed byte verifications
MEM_BLOCK             equ 01A0h       ; most recently processed 16-byte block
; Cleared in monitor_ready, copied with the state page at PC boot.
SMART_PHASE           equ 01A2h       ; 0=start, FEh=ready, FDh=IRQ wait, else last OUT
SMART_RETRIES         equ 01A3h
SMART_SETTLE          equ 01A4h
SMART_START_TICK      equ 01A5h       ; low word of RT_TICKS
SMART_SESSION         equ 01A7h       ; acknowledged F1/F5, zero when disconnected
SMART_REQUEST         equ 01A8h       ; requested mailbox session, independent of input
SMART_DRAIN           equ 01A9h       ; finish pending key before video
SD_DRIVE              equ 01AAh       ; drive in the pane and on its page: 0=A, 1=B, 2=C
SD_ITEM               equ 01ABh
SD_JOB                equ 01ACh
SD_STATUS             equ 01ADh
SD_COUNT              equ 01AEh
RESTART_PENDING       equ 01AFh       ; finish a UART key reply before reset
RAM_SKIPPED           equ 01B0h       ; responding banks outside the verified prefix
; Monitor-only video work fits below IRQ test state, including during RAM test.
UI_LINE               equ 01C0h       ; one 40-character menu row
UI_ROWS               equ 01E8h       ; 25 pending row bits, low row first
UI_PAGE               equ 01ECh
UI_SELECTION          equ 01EDh       ; highlighted menu or list row, zero for none
UI_ROW                equ 01EEh
UI_OFFSET             equ 01EFh
UI_LENGTH             equ 01F0h
UI_BEGIN              equ 01F1h       ; 0 inside a frame, else video_menu_begin mode
DRIVE_ITEM            equ 01F2h       ; select, access, eject
SMART_TEXT_ONLY       equ 01F3h       ; failed F5, fall back to F1 until disconnect
VIDEO_ACTIVE          equ 01F4h       ; local console selected, fixed after boot
UI_PENDING            equ 01F5h
IRQ_TEST_COUNT        equ 01F6h       ; IRQ0 handler counter (u16)
VIDEO_GRAPHICS        equ 01F8h       ; OS only, set after graphics acknowledgement
VIDEO_TEXT_MODE       equ 01F9h       ; selected text mode, also on graphics exit
SD_KNOWN              equ 01FAh       ; failed automatic queries, or SD_VALID
SMART_RECORD          equ 01FBh       ; payloads left in a key record, bit 7 for modifiers
SMART_VALUE           equ 01FCh       ; u16, its bits so far
SMART_SYNC            equ 01FEh       ; cleared when the module has no more events
IRQ_TEST_SEQUENCE     equ 01FFh

; Flasher entry sequence in unused space after the API keyboard state.
EEPROM_MODE_SEQUENCE  equ 0260h
EEPROM_STATE_END      equ 0261h
MEM_ADDR_HI           equ 0262h       ; physical address bits 16..19
MEM_BLOCK_HI          equ 0263h
MEM_FAIL_HI           equ 0264h
RAM_BANK_MASK         equ 0265h       ; bits 0..4 = consecutive tested banks
RAM_BLOCKS            equ 0266h       ; exclusive upper limit in 64-KiB blocks
RAM_TEST_STATE        equ 0267h       ; 0=idle, 1=running, 2=done, 3=cancelled
RAM_TEST_UNITS        equ 0268h       ; uint32 processed 16-byte slices, all phases
RAM_TEST_SEQUENCE     equ 026Ch
RAM_TEST_START_VALID  equ 026Dh       ; immediate START retry cache
RAM_TEST_REMOTE       equ 026Eh       ; UART-owned test requires heartbeat
RAM_TEST_HEARTBEAT    equ 026Fh       ; remaining monitor iterations (u16)
; Terminal output queue plus retry snapshot, within the protected state page.
TERMINAL_QUEUE        equ 0271h       ; 64 bytes
TERMINAL_REPLAY       equ 02B1h       ; 64-byte last poll snapshot
TERMINAL_COUNT        equ 02F1h
TERMINAL_LENGTH       equ 02F2h
TERMINAL_SEQUENCE     equ 02F3h
TERMINAL_VALID        equ 02F4h
TERMINAL_FLAGS        equ 02F5h
TERMINAL_CAPACITY     equ 64
PIC_PRESENT           equ 02F6h       ; POST IMR read/write check, 0=not detected, 1=detected
PIT_PRESENT           equ 02F7h       ; 8254 read-back status check
PIT_RUNNING           equ 02F8h       ; counter 0 decreased during POST
IRQ_TEST_RESULT       equ 02F9h
IRQ_TEST_VALID        equ 02FAh
MEM_BAD_CELLS         equ 02FBh       ; one bit per 16 KiB, one byte per 128 KiB bank
MEM_STATE_END         equ MEM_BAD_CELLS + 5
RAM_TEST_HEARTBEAT_TICKS equ 32768     ; software budget, not wall-clock time

%if MEM_STATE_END > STATE_END_OFFSET || IRQ_TEST_SEQUENCE >= BIOS_STATE_SIZE
    %error BIOS state overlaps payload or API RAM
%endif

PAGE_MENU equ 0
PAGE_POST equ 1
PAGE_CONFIRM equ 2
PAGE_TEST equ 3
PAGE_RESULT equ 4
PAGE_DIAGNOSTICS equ 5
PAGE_CANCELLED equ 6
PAGE_IRQ_TEST equ 7
PAGE_IRQ_RESULT equ 8
PAGE_IMAGES equ 9
PAGE_SD_BUSY equ 10
PAGE_SD_ERROR equ 11
PAGE_DRIVE equ 12
PAGE_EXIT equ 13
MENU_DIAGNOSTICS_INDEX equ 3         ; follows drives A, B and C
MENU_EXIT_INDEX equ 5
MENU_ITEMS equ MENU_EXIT_INDEX + 1
DIAG_ITEMS equ 2

%include "uart/constants.inc"

KEY_UP equ 1
KEY_DOWN equ 2
KEY_ENTER equ 3
KEY_BACK equ 4
