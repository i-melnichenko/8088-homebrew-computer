; Foreground only, ES=BIOS state. A video word consists of an operation
; with the high nibble, followed by 9x with the low nibble. Acks alternate
; 7Fh (never a key) and D5h (also the F5h start ack).
TFT_TEXT    equ 80h
TFT_ATTR    equ 0A0h
TFT_LITERAL equ 0C0h
TFT_CONTROL equ 0E0h
TFT_CLEAR   equ 46h
TFT_HIDE    equ 47h
TFT_SHOW    equ 48h
TFT_DEBUG   equ 4Ah                 ; 49h is reserved by packed SD reads
TFT_UI      equ 4Bh                 ; padded monitor bands until TFT_CLEAR
TFT_COLS    equ 40
TFT_ROWS    equ 30

; Start a fresh session at disk boot. An absent/old module keeps 80x25 and F0/F1.
; AX, BX, CX, DX clobbered.
smart_video_boot:
    call smart_irq_reset
    mov byte [es:SMART_GRAPHICS], 0
    mov byte [es:SMART_VIDEO], 0
    mov ax, 4BF0h
    call smart_exchange
    jc .fallback
    mov ax, 0D5F5h
    call smart_exchange
    jc .fallback
    mov byte [es:SMART_OFFLINE], 0
    mov byte [es:SMART_VIDEO], 1
    mov byte [es:SMART_PHASE], SMART_READY
    mov byte [es:SMART_SETTLE], 0
    mov ax, (TFT_CONTROL << 8) | TFT_CLEAR
    call smart_video_send
    call smart_debug_arm
    cmp byte [es:SMART_PHASE], SMART_READY
    je .done
.fallback:
    mov byte [es:SMART_VIDEO], 0
    mov byte [es:SMART_PHASE], SMART_IDLE
    mov byte [es:SMART_SETTLE], 0
.done:
    ret

; Older TFT firmware acknowledges unknown controls as no-ops.
smart_debug_arm:
    cmp byte [es:OS_RUNNING], 1
    jne .done
    mov ax, (TFT_CONTROL << 8) | TFT_DEBUG
    call smart_video_send
.done:
    ret

; Video words alternate distinct tags. Poll briefly while the ESP32 is
; already servicing the bus. A row transfer or scheduler pause may take
; longer, so continue with the normal timeout without a second OUT.
smart_video_exchange:
    out SMART_IO_PORT, al
    mov cx, 32
.poll:
    in al, SMART_IO_PORT
    cmp al, ah
    jne .retry
    in al, SMART_IO_PORT
    cmp al, ah
    je .ready                       ; CF clear after two matching samples
.retry:
    loop .poll
    jmp short smart_exchange_wait
.ready:
    ret

; AL=request, AH=expected reply. Leave time between samples, pump UART
; even on a lost reply. Preserves BX, SI, DI, BP. CF=timeout.
smart_exchange:
    out SMART_IO_PORT, al
smart_exchange_wait:
    mov dx, 95
.wait:
    mov cx, 128
.delay:
    loop .delay
    in al, SMART_IO_PORT
    cmp al, ah
    jne .again
    in al, SMART_IO_PORT
    cmp al, ah
    je .done                         ; CF clear
.again:
    test dl, 3
    jnz .retry
    call runtime_pump
.retry:
    dec dx
    jnz .wait
    stc
.done:
    ret

; AH=operation, AL=byte. All registers preserved. Never write C0 while
; a utility owns it. A failed transfer falls back to UART until resync.
smart_video_send:
    cmp byte [es:SMART_VIDEO], 0
    je .skip
    cmp byte [es:SMART_OFFLINE], 0
    jne .skip
    cmp byte [es:SMART_PHASE], SMART_PAUSED
    je .skip
    push ax
    push bx
    push cx
    push dx
    push si
    push ds
    push cs
    pop ds
    push ax
    ; A previous INT 16h peek may have left a key in flight. Drain that
    ; response into the ring before overwriting U4. No following poll.
    mov si, 128
.drain:
    cmp byte [es:SMART_PHASE], SMART_READY
    je .ready
    push si
    call smart_keyboard_drain
    pop si
    call runtime_pump
    dec si
    jnz .drain
    pop ax
    jmp short .failed
.ready:
    pop bx
    mov al, bl
    mov cl, 4
    shr al, cl
    or al, bh
    mov ah, 7Fh
    call smart_video_exchange
    jc .failed
    mov al, bl
    and al, 0Fh
    or al, 90h
    mov ah, 0D5h
    call smart_video_exchange
    jnc .done
.failed:
    ; One bounded timeout per outage. INT 16h reestablishes the link.
    mov byte [es:SMART_GRAPHICS], 0
    mov byte [es:SMART_PHASE], SMART_IDLE
    mov byte [es:SMART_SETTLE], 0
    mov byte [es:SMART_OFFLINE], 1
    cmp byte [es:OS_RUNNING], 0
    jne .done
    mov byte [es:SMART_VIDEO], 0
.done:
    pop ds
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
.skip:
    ret

; DH=row DL=column. All registers preserved.
smart_video_position:
    push ax
    mov ah, TFT_CONTROL
    mov al, dl
    call smart_video_send
    mov al, dh
    add al, TFT_COLS
    call smart_video_send
    pop ax
    ret
