; Foreground mailbox primitives shared by the BIOS and the RAM flasher.
; Each image provides its own smart_exchange_wait timeout and UART policy.
SMART_IO_PORT equ 0C0h
SMART_CONTROL equ 0E0h
SMART_IDLE    equ 00h
SMART_READY   equ 0FEh               ; video ack, next keyboard request = 60h
SMART_DISPLAY equ 0F5h
SMART_HELLO   equ 0F0h
SMART_KEYS    equ 0F1h
SMART_END     equ 0F2h

; Short exchange for successive tagged strobes. Poll briefly while the ESP32 is
; already servicing the bus. A row transfer or scheduler pause may take
; longer, so continue with the normal timeout without a second OUT.
smart_fast_exchange:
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
    jmp smart_exchange_wait
.ready:
    ret

; BH=operation, BL=byte. CF=timeout. Clobbers AX/CX/DX.
smart_word:
    mov al, bl
    mov cl, 4
    shr al, cl
    or al, bh
    mov ah, 7Fh
    call smart_fast_exchange
    jc .failed
    mov al, bl
    and al, 0Fh
    or al, 90h
    mov ah, 0D5h
    jmp smart_fast_exchange
.failed:
    ret
