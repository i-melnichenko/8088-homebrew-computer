%ifndef CUSTOM_PRESENT
; Preserve the caller's registers and BIOS cursor. INT 10h/09h writes
; one run of identical CP437 cells without advancing the cursor.
present:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push ds
    push es
    cld
    push cs
    pop ds
    push cs
    pop es
    xor bx, bx
    mov ah, 3
    int 10h
    push dx
    mov si, page
    mov di, previous
.next:
    mov cx, previous
    sub cx, si
    jz .done
    shr cx, 1
    repe cmpsw
    je .done
    sub si, 2
    sub di, 2
    mov ax, si
    sub ax, page
    mov bl, COLS * 2
    div bl
    mov dh, al
    mov dl, ah
    shr dl, 1
    mov ah, 2
    int 10h
    mov ax, [si]
    xor cx, cx
.run:
    stosw
    add si, 2
    inc cx
    cmp si, previous
    jae .send
    cmp ax, [si]
    je .run
.send:
    mov bl, ah
    mov ah, 9
    int 10h
    jmp .next
.done:
    pop dx
    mov ah, 2
    int 10h
    pop es
    pop ds
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    ret

%endif

old_video dd 0
old_serial dd 0
old_keys  dd 0
old_mouse dd 0
dirty     db 0
painting  db 0
program   db PROGRAM,0
load_error db 'Cannot load '
load_name db PROGRAM,13,10,'$'
video_error db APP_NAME, ' requires Smart IO text video.',13,10,'$'
params    dw 0, 80h
tail_seg  dw 0, 5Ch
fcb1_seg  dw 0, 6Ch
fcb2_seg  dw 0

align 16
page      equ $
previous  equ page + BYTES
stack_top equ previous + BYTES + 512
