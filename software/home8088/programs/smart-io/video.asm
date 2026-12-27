; HOME8088 mode and palette test. All output uses the BIOS video API.
BITS 16
CPU 8086
ORG 100h
    cld
    push cs
    pop ds
narrow:
    mov ax, 1
    jmp short text
wide:
    mov ax, 3
text:
    int 10h
    jc absent
    mov ah, 0Fh
    int 10h
    mov [columns], ah
    mov ah, 1
    mov cx, 2000h
    int 10h
    mov si, title40
    cmp byte [columns], 40
    je .title
    mov si, title80
.title:
    mov dx, 0102h
    call line
    mov dx, 0302h
    xor bx, bx
.bar:
    mov ah, 2
    int 10h
    mov ax, 09DBh
    xor cx, cx
    mov cl, [columns]
    sub cl, 4
    int 10h
    inc dh
    inc bl
    cmp bl, 16
    jb .bar
    jmp short prompt
graphics:
    mov ax, 4
    int 10h
    jc absent
    mov dx, 0102h
    mov bx, 3
    mov si, title4
    call line
    ; A four-color strip in each bank of the 320x200 CGA page.
    mov dx, 16 * 80 + 4
    mov di, 64
.row:
    mov si, strip
    mov cx, 72
    mov ah, 80h
    int 10h
    jc absent
    add dx, 2000h
    int 10h
    jc absent
    sub dx, 2000h - 80
    dec di
    jnz .row
prompt:
    mov dx, 1602h
    mov si, keys
    mov bx, 3
    call line
.wait:
    xor ah, ah
    int 16h
    cmp al, '1'
    je narrow
    cmp al, '2'
    je wide
    cmp al, '3'
    je graphics
    cmp al, 1bh
    jne .wait
    int 20h                         ; HOME8088 restores mode 03h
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
    test al, al
    jz .done
    mov ah, 0Eh
    int 10h
    jmp puts
.done:
    ret

columns db 0
title40 db 'INT 10h   01h   40x25   CP437',0
title80 db 'INT 10h   03h   80x25   ABCDEFGHIJKLMNOPQRSTUVWXYZ  abcdefghijklmnopqrstuvwxyz',0
title4  db 'INT 10h   04h   320x200   CGA',0
keys    db '1 40x25  2 80x25  3 CGA  Esc Exit',0
missing db 'Video mode unavailable. Press a key.',0
strip:  times 18 db 55h
        times 18 db 0AAh
        times 18 db 0FFh
        times 18 db 0
