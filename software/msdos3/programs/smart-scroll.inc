; Apply INT 10h/AH=06h or 07h to the text page in RAM. Same registers as the
; BIOS call, all preserved. The window is clipped to the page.
; Copy whole rows in the safe direction, then fill the exposed rows.
scroll_page:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push bp
    push ds
    push es
    cmp dl, COLS
    jb .width
    mov dl, COLS - 1
.width:
    cmp dh, 25
    jb .height
    mov dh, 24
.height:
    cmp cl, dl
    ja .done
    cmp ch, dh
    ja .done
    push cs
    pop ds
    push cs
    pop es
    cld
    mov bl, al
    sub dl, cl
    inc dl                         ; width
    sub dh, ch
    inc dh                         ; rows remaining
    mov bp, COLS * 2
    cmp ah, 7
    jne .up
    add ch, dh
    dec ch
    neg bp
.up:
    mov al, ch
    mov ah, COLS
    mul ah
    xor ch, ch
    add ax, cx
    shl ax, 1
    add ax, page
    mov di, ax
    mov al, bl
    xor ah, ah
    push dx
    mul bp
    pop dx
    add ax, di
    mov si, ax
    mov ah, bh
    mov al, ' '
    mov cl, dl
.row:
    push cx
    push di
    push si
    test bl, bl
    jz .fill
    cmp dh, bl
    jbe .fill
    rep movsw
    jmp short .next
.fill:
    rep stosw
.next:
    pop si
    pop di
    pop cx
    add di, bp
    add si, bp
    dec dh
    jnz .row
.done:
    pop es
    pop ds
    pop bp
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    ret
