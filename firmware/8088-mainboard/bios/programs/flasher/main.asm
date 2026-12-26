BITS 16
CPU 8086
ORG 0

; EEPROM flasher command loop, assembled separately with ORG 0.
; This small image is embedded in bios.bin, copied to SRAM and entered at zero.
; UART configuration/FIFOs are preserved across the handoff. No ROM services
; or software interrupts are used; only EEPROM data reads touch ROM addresses.
%define RAM_FLASHER 1
jmp eeprom_start

%include "memory.inc"
%include "state.inc"
%include "uart16550.inc"
%include "uart/framing.inc"
%include "range.inc"
%include "read.inc"
%include "write.inc"
%include "video.inc"
%include "ui/rows.inc"
%include "screen.inc"
%include "page.inc"

eeprom_iret:
    iret

eeprom_start:
    cli
    cld
    mov sp, SRAM_STACK_TOP
    ; Even a stray NMI must not fetch an instruction from a busy EEPROM.
    mov ax, ss
    test ax, ax
    jnz .no_ivt
    mov es, ax
    mov word [es:2*4], eeprom_iret
    mov [es:2*4+2], cs
.no_ivt:
    mov ax, cs
    mov ds, ax
    LOAD_STATE ax
    mov es, ax
    mov word [es:RX_COUNT], 0
    mov byte [es:RX_DROP], 0
    mov dx, UART_IER
    xor al, al
    out dx, al
    mov byte [es:VIDEO_ACTIVE], 0   ; discard any unfinished monitor frame
    mov byte [es:SCREEN_POSITION], 80
    mov bx, eeprom_screen_ready
    xor dx, dx
    call eeprom_screen_update
    ; The request remains in DECODE_BUFFER. ACK is generated entirely in RAM.
    call monitor_reply

eeprom_loop:
    call monitor_read_frame
    jc .screen
    call eeprom_dispatch
.screen:
    call eeprom_lcd_step
    call eeprom_video_step
    jmp eeprom_loop

eeprom_dispatch:
    mov al, [es:DECODE_BUFFER + 1]
    cmp al, PROTO_PING
    je eeprom_ping
    cmp al, PROTO_RESET
    je eeprom_reset
    cmp al, PROTO_BIOS_READ
    jne .write
    jmp eeprom_read
.write:
    cmp al, PROTO_BIOS_WRITE
    jne .mode
    jmp eeprom_write
.mode:
    cmp al, PROTO_BIOS_FLASHER_MODE
    je eeprom_mode_retry
    jmp eeprom_blocked

eeprom_ping:
    cmp word [es:DECODE_BUFFER + 3], 0
    jne eeprom_common_error
    xor al, al
    jmp monitor_reply

eeprom_reset:
    cmp word [es:DECODE_BUFFER + 3], 0
    jne eeprom_common_error
    cmp byte [eeprom_started], 0
    je .allowed
    cmp word [eeprom_next], 8000h
    jne .blocked
.allowed:
    xor al, al
    call monitor_reply
    call monitor_wait_tx_empty
    jmp ROM_SEGMENT:0000h
.blocked:
    mov bx, eeprom_screen_reset_blocked
    xor dx, dx
    call eeprom_screen_update
    mov al, 18
    jmp monitor_reply

eeprom_mode_retry:
    ; A lost entry ACK may be retried; no fresh entry/restart is accepted here.
    cmp word [es:DECODE_BUFFER + 3], 0
    jne .blocked
    mov al, [es:DECODE_BUFFER + 2]
    cmp al, [es:EEPROM_MODE_SEQUENCE]
    jne .blocked
    xor al, al
    jmp monitor_reply
.blocked:
eeprom_blocked:
    mov bx, eeprom_screen_blocked
    xor dx, dx
    call eeprom_screen_update
    mov al, 20
    jmp monitor_reply

eeprom_common_error:
    mov bx, eeprom_screen_bad_request
    xor dx, dx
    call eeprom_screen_update
    mov al, 5
    jmp monitor_reply

; SRAM scratch starts just past the copied image. A fresh handoff copies
; eeprom_last_valid=0, so no cache byte is read before the first full save.
eeprom_last_data:
%if ($ - $$) + PROTO_MAX_PAYLOAD - 4 > FLASHER_MAX_SIZE
    %error Flasher and write retry buffer exceed available SRAM
%endif
