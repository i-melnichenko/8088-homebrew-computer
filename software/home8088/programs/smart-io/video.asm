; HOME8088 demonstration of INT 10h page-zero text attributes.
BITS 16
CPU 8086
ORG 100h
    cld
    push cs
    pop ds
    mov ah, 0Fh
    int 10h
    cmp ax, 2801h
    jne absent
    mov ax, 3
    int 10h
    mov ah, 1
    mov cx, 2000h
    int 10h
    mov dx, 0208h
    mov si, title
    call line
    mov dx, 0604h
    xor bx, bx
.bar:
    mov ah, 2
    int 10h
    mov ax, 09DBh
    mov cx, 32
    int 10h
    inc dh
    inc bl
    cmp bl, 16
    jb .bar
    mov dx, 1909h
    mov si, prompt
    call line
    xor ah, ah
    int 16h
    mov ax, 3
    int 10h
    int 20h
absent:
    mov si, missing
    call puts
    xor ah, ah
    int 16h
    int 20h
line:
    xor bh, bh
    mov ah, 2
    int 10h
puts:
    lodsb
    or al, al
    jz .done
    mov ah, 0Eh
    int 10h
    jmp puts
.done:
    ret
title db 'SMART IO   40x30   CP437',0
prompt db 'Press any key to exit',0
missing db 'No 40x30 BIOS console. Press a key.',0
