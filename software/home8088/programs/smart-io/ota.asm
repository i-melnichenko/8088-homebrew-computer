BITS 16
CPU 8086
ORG 100h
%include "port.inc"
%ifndef PORT
%define PORT 0xC0
%endif
%if PORT != 0xA0 && PORT != 0xC0
%error "Unsupported window"
%endif

    cld
    push cs
    pop ds
    smart_owner 1
    mov si, starting
    call puts
    ; Hold each byte across several ESP32 sampling periods.
    mov al, 0D9h
    call send
    mov al, 46h
    call send
    mov al, 0BEh
    call send
    mov ah, 07h
    int 60h
    jc timeout
    mov bp, ax
    mov al, 0B0h
    out PORT, al
.wait:
    call pause
    in al, PORT
    cmp al, 5Dh
    je .ready
    mov ah, 07h
    int 60h
    jc timeout
    sub ax, bp
    cmp ax, 40*18
    jb .wait
    jmp timeout
.ready:
    mov bl, 0B1h
    call nibble
    mov si, lan
    or al, al
    jz .show
    mov si, ap
.show:
    call puts
.octet:
    call nibble
    mov bh, al
    mov cl, 4
    shl bh, cl
    call nibble
    or al, bh
    xor ah, ah
    call decimal
    cmp bl, 0BAh
    je .done
    mov al, '.'
    call putc
    jmp .octet
.done:
    mov si, ready
    jmp finish
timeout:
    mov si, failed
finish:
    call puts
    xor ah, ah
    int 16h
    smart_owner 0
    int 20h

; BL = command B1..B9. Check high tag before consuming each nibble.
nibble:
    mov al, bl
    out PORT, al
    mov dh, bl
    mov cl, 4
    shl dh, cl
    mov di, 32
.retry:
    call pause
    in al, PORT
    mov ah, al
    and ah, 0F0h
    cmp ah, dh
    je .ok
    dec di
    jnz .retry
    jmp timeout
.ok:
    inc bl
    and al, 15
    ret

send:
    out PORT, al
pause:
    mov ah, 01h                 ; service boardctl during the ESP restart
    int 16h
    mov cx, 8192
.delay:
    loop .delay
    ret

decimal:
    xor dx, dx
    mov cx, 10
    div cx
    push dx
    or ax, ax
    jz .digit
    call decimal
.digit:
    pop ax
    add al, '0'
    jmp putc
puts:
    lodsb
    or al, al
    jz .done
    call putc
    jmp puts
.done:
    ret
putc:
    push bx
    push si
    mov ah, 0Eh
    xor bx, bx
    int 10h
    pop si
    pop bx
    ret

starting db 'Smart IO starting OTA. Wait up to 40s...',13,10,0
lan db 'Home Wi-Fi: ',0
ap db 'Fallback AP (python3 ota.py ap): ',0
ready db 13,10,'OTA ready for 5 min. On Mac: pio run -t ota',13,10
      db 'Keep power on. Press a key after upload.',13,10,0
failed db 'OTA not ready. Check firmware and port. Press a key.',13,10,0
