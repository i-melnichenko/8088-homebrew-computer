; Smart IO Rev 1.0, CS6. One foreground step per idle pass or INT 16h
; poll. Never spin on a peripheral or access the expansion bus from IRQs.
; ES = relocated BIOS state, DS = ROM. Clobbers AX/BX/CX/DX/SI and flags.
SMART_IO_PORT equ 0C0h
SMART_IDLE    equ 00h
SMART_READY   equ 0FEh               ; video ack, next keyboard request = 60h
SMART_DISPLAY equ 0F5h
SMART_PAUSED  equ 0FFh
SMART_HELLO   equ 0F0h
SMART_TEXT    equ 0F1h
SMART_END     equ 0F2h
SMART_POLL    equ 60h
SMART_TRIES   equ 192
SMART_TICKS   equ 4                  ; about 220 ms on boards with IRQ0

smart_keyboard_drain:
    mov byte [es:SMART_DRAIN], 1
    call smart_poll_link
    mov byte [es:SMART_DRAIN], 0
    ret

smart_keyboard_step:
    cmp byte [es:SMART_PHASE], SMART_PAUSED
    je .return
    call keyboard_peek               ; keep a pending AX key stable for AH=01
    jnc .return
    jmp short smart_poll_link
.return:
    ret
smart_poll_link:
    cmp byte [es:SMART_SETTLE], 0
    je .sample
    dec byte [es:SMART_SETTLE]
.return:
    ret
.sample:
    mov bl, [es:SMART_PHASE]
    test bl, bl
    jz .hello
    cmp bl, SMART_READY
    je .poll
    in al, SMART_IO_PORT
    mov ah, al
    in al, SMART_IO_PORT
    cmp al, ah
    jne .stale
    cmp bl, SMART_HELLO
    je .hello_reply
    cmp bl, SMART_TEXT
    je .text_reply

    cmp bl, SMART_DISPLAY
    je .display_reply

    ; The response tag must echo the alternating command bit. Never
    ; consume an old latch value twice, even if both keys are identical.
    rol ah, 1
    xor ah, bl
    test ah, 1
    jnz .stale
    and al, 7Fh
    cmp al, 7Fh                      ; floating FFh
    je .stale
    cmp byte [es:SMART_DRAIN], 0
    je .keep_polling
    mov byte [es:SMART_PHASE], SMART_READY
    jmp smart_key_enqueue
.keep_polling:
    push ax
    mov al, bl
    xor al, 1
    call .send
    pop ax
    jmp smart_key_enqueue
.hello_reply:
    cmp al, 4Bh
    jne .absent
    mov al, SMART_DISPLAY
    cmp byte [es:SMART_VIDEO], 0
    jne .send
%ifndef UI_LCD_ONLY
    cmp byte [es:OS_RUNNING], 0
    jne .text
    cmp byte [es:UI_TEXT_ONLY], 0
    je .send
.text:
%endif
    mov al, SMART_TEXT               ; no UI messages, device names or PINs
    jmp short .send
.display_reply:
    cmp al, 0D5h
    jne .stale
    mov byte [es:SMART_VIDEO], 1
    mov byte [es:SMART_OFFLINE], 0
    mov byte [es:SMART_PHASE], SMART_READY
    ret
.text_reply:
    cmp al, 0C2h
    jne .stale
.poll:
    mov al, SMART_POLL
    jmp short .send
.absent:
    cmp byte [es:OS_RUNNING], 0
    jne .wait
    mov byte [es:SMART_VIDEO], 0
.wait:
    ; U4 retains F0h even if ESP32 is still booting. Check occasionally
    ; without blocking the UART or repeatedly writing an empty slot.
    mov byte [es:SMART_SETTLE], 16
    ret
.stale:
    dec byte [es:SMART_RETRIES]      ; fallback when PIT/IRQ0 unavailable
    jz .hello
    call .ticks
    sub ax, [es:SMART_START_TICK]
    cmp ax, SMART_TICKS
    jb .return
.hello:
    ; Preserve OS video geometry through outages. In the monitor a failed
    ; F5 still permits F1 input. A later disconnect enables discovery again.
    cmp byte [es:OS_RUNNING], 0
    jne .start
    cmp bl, SMART_IDLE
    je .start
    mov byte [es:SMART_VIDEO], 0
    mov byte [es:UI_TEXT_ONLY], 0
    cmp bl, SMART_DISPLAY
    jne .start
    mov byte [es:UI_TEXT_ONLY], 1
.start:
    mov al, SMART_HELLO
.send:
    out SMART_IO_PORT, al
    mov [es:SMART_PHASE], al
    mov byte [es:SMART_RETRIES], SMART_TRIES
    mov byte [es:SMART_SETTLE], 3    ; leave foreground time for U4 -> U8
    call .ticks
    mov [es:SMART_START_TICK], ax
    ret
.ticks:
    RUNTIME_ENTER
    mov ax, [es:RT_TICKS]
    RUNTIME_LEAVE
    ret

; AL = seven-bit payload. Deliver PC-style keys through the same BDA
; ring as UART input. 00..04 are statuses/reserved, never keystrokes.
smart_key_enqueue:
    cmp al, 20h
    jae .ascii
    cmp al, 08h
    je .ascii
    cmp al, 09h
    je .ascii
    cmp al, 0Dh
    je .ascii
    cmp al, 1Bh
    je .ascii
    cmp al, 1Ch                      ; Ctrl+C (03h is a status on the wire)
    je .break
    cmp al, 1Ah
    je .eof
    mov bx, smart_extended
    cs xlat
    test al, al
    jz .ignore
    mov ah, al
    xor al, al
    jmp keyboard_enqueue
.break:
    mov ax, 2E03h
    jmp keyboard_enqueue
.eof:
    mov ax, 2C1Ah
    jmp keyboard_enqueue
.ascii:
    call api_key_scan
    jmp keyboard_enqueue
.ignore:
    ret
smart_extended:
    db 0,0,0,0,0,48h,50h,4Bh       ; 05..07 up/down/left
    db 0,0,4Dh,47h,4Fh,0           ; 0A..0C right/home/end
    db 49h,51h,52h,53h              ; 0E..11 PgUp/PgDn/Insert/Delete
    db 3Bh,3Ch,3Dh,3Eh,3Fh,40h,41h,42h ; 12..19 F1..F8
    db 0,0,0,43h,44h,0              ; 1D..1E F9..F10

; INT 60h AH=0Bh, BX='SI' (5349h), DX=port. AL=1 grants exclusive
; mailbox use to KBD/OTA. AL=0 resumes with a fresh handshake.
smart_keyboard_owner:
    cmp bx, 5349h
    jne api_error
    cmp dx, SMART_IO_PORT
    jne api_error
    cmp al, 1
    ja api_error
    jb .resume
    mov byte [es:SMART_PHASE], SMART_PAUSED
    mov al, SMART_END
    out SMART_IO_PORT, al
    jmp api_board_ok
.resume:
    mov byte [es:SMART_PHASE], SMART_IDLE
    mov byte [es:SMART_SETTLE], 0
    jmp api_board_ok
