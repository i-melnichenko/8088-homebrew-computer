%ifndef BIOS_API_INC
%define BIOS_API_INC
; Lightweight SDK: only constants and INT wrappers, no hardware drivers.
BIOS_INT_VIDEO equ 10h
BIOS_INT_SERIAL equ 14h
BIOS_INT_KEYBOARD equ 16h
BIOS_INT_BOARD equ 60h
BIOS_API_VERSION equ 1
BIOS_API_SIGNATURE equ 0B105h
BIOS_API_FEATURES equ 01FFh
BIOS_API_FEATURE_SMART_IO equ 0100h
BIOS_API_FEATURE_CONSOLE_INFO equ 0080h
BIOS_API_FEATURE_UART_BLOCK equ 0040h
BIOS_API_FEATURE_TIME equ 0020h
BIOS_RUNTIME_TIMER equ 1
BIOS_RUNTIME_UART equ 2
BIOS_API_FEATURE_HOST_KEYBOARD equ 0010h
BIOS_LCD_COLUMNS equ 20
BIOS_LCD_ROWS equ 4

%macro bios_lcd_clear 0
    mov ah, 01h
    int BIOS_INT_BOARD
%endmacro
%macro bios_lcd_line 2
    mov dh, %1
    mov si, %2
    mov ah, 02h
    int BIOS_INT_BOARD
%endmacro
%macro bios_lcd_glyph 2
    mov al, %1
    mov si, %2
    mov ah, 03h
    int BIOS_INT_BOARD
%endmacro
%macro bios_lcd_cell 3
    mov dh, %1
    mov dl, %2
    mov al, %3
    mov ah, 04h
    int BIOS_INT_BOARD
%endmacro
%macro bios_set_cursor 0             ; DX = row:column, preserve BX
    push bx
    xor bh, bh
    mov ah, 02h
    int BIOS_INT_VIDEO
    pop bx
%endmacro
%macro bios_putc 0                   ; AL = character, preserve BX
    push bx
    xor bh, bh
    mov ah, 0Eh
    int BIOS_INT_VIDEO
    pop bx
%endmacro
%macro bios_print 1                  ; ASCIZ via board extension
    mov si, %1
    mov ah, 05h
    int BIOS_INT_BOARD
%endmacro
%macro bios_key_read 0
    xor ah, ah
    int BIOS_INT_KEYBOARD
%endmacro
%macro bios_key_peek 0               ; ZF=1 if empty, otherwise AX=key
    mov ah, 01h
    int BIOS_INT_KEYBOARD
%endmacro
%macro bios_uart_putc 0              ; AL = byte, return AH=status
    push dx
    xor dx, dx
    mov ah, 01h
    int BIOS_INT_SERIAL
    pop dx
%endmacro
%macro bios_uart_print 1
    pushf
    cld
    push ax
    push dx
    push si
    xor dx, dx
    mov si, %1
%%next:
    lodsb
    test al, al
    jz %%done
    mov ah, 01h
    int BIOS_INT_SERIAL
    jmp %%next
%%done:
    pop si
    pop dx
    pop ax
    popf
%endmacro
; AH=06: DX runtime flags, CX integer tick-rate hint (18 for 18.2065 Hz, 0 if unavailable), AX=0, CF=0.
%macro bios_runtime_info 0
    mov ah, 06h
    int BIOS_INT_BOARD
%endmacro
; AH=07: DX:AX 32-bit hardware ticks, CF=1 if unavailable.
%macro bios_ticks 0
    mov ah, 07h
    int BIOS_INT_BOARD
%endmacro
; CX milliseconds. AL=0 hardware timer, AL=1 approximate software fallback.
; Services terminal frames; does not consume queued keys. CX is preserved.
%macro bios_delay 0
    mov ah, 08h
    int BIOS_INT_BOARD
%endmacro
; DS:SI buffer, CX length. AX accepted bytes, DX=0 success/1 timeout/2 range.
; CF=1 on failure; SI/CX and other registers are preserved.
%macro bios_uart_write 0
    mov ah, 09h
    int BIOS_INT_BOARD
%endmacro
; Smart IO records. AL=operation, ES:DI=buffer. BIOS_SMART_IMAGES: BX=0 for floppy
; images, 1 for hard disks, plus 16 for every page after the first. BIOS_SMART_DRIVES:
; BH=0 for A or 1 for B, BL=action. BIOS_SMART_SELECT takes an index in the last page
; read. BX=0000h queries A and B. BX=0200h queries C. Only Setup can change C.
; CF=1 on failure, AH=module status, 80h without an answer, 86h if unsupported.
BIOS_SMART_IMAGES       equ 1        ; read count and 16 names of 17 bytes
BIOS_SMART_DRIVES       equ 5        ; two 18-byte records, A and B or C twice
BIOS_SMART_NET_STATUS   equ 12       ; read 64 bytes
BIOS_SMART_NET_COMMAND  equ 13       ; write 98 bytes
BIOS_SMART_NET_LIST     equ 14       ; read 409 bytes, consumes the scan
BIOS_SMART_CLOCK        equ 15       ; read 12 bytes, UTC time/date and ticks
BIOS_SMART_SELECT       equ 10h      ; plus the index in BIOS_SMART_IMAGES
BIOS_SMART_READONLY     equ 20h
BIOS_SMART_WRITABLE     equ 30h
BIOS_SMART_EJECT        equ 40h
%macro bios_smart_request 0
    mov ah, 0Bh
    int BIOS_INT_BOARD
%endmacro
; AX host input mode (0 raw, 1 keyboard, 2 terminal), DX bit0 LCD output supported (not physical presence).
%macro bios_console_info 0
    mov ah, 0Ah
    int BIOS_INT_BOARD
%endmacro
%endif
