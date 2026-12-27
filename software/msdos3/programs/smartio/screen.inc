; A 40x25 page in memory. `present` sends the cells that changed.
; Layout and colors follow the BIOS menu.
COLS       equ 40
ROWS       equ 25
LIST_ROWS  equ ROWS - 5                  ; from row 2 to a message above the keys
CELLS      equ COLS * ROWS
INK_TEXT   equ 70h
INK_VALUE  equ 71h
INK_ERROR  equ 74h
INK_RULE   equ 78h
INK_BAR    equ 1Fh
INK_KEY    equ 1Eh
INK_ALERT  equ 4Fh
INK_FIELD  equ 0F0h
RULE_COL   equ 19
PANE_COL   equ 21
PANE_WIDTH equ 18
RIGHT_COL  equ 38                        ; last text column
%define CELL(row, col) (page + ((row) * COLS + (col)) * 2)

; CF=1 without Smart IO text video.
screen_open:
    mov ax, 1
    int 10h
    jc .done
    mov ah, 1
    mov cx, 2000h                    ; hide the cursor
    int 10h
    mov di, previous
    mov cx, CELLS
    mov ax, 0FFFFh                   ; differs from every cell
    rep stosw
    clc
.done:
    ret

screen_close:
    mov ax, 3
    int 10h
    mov ah, 1
    mov cx, 0607h
    int 10h
    ret

; SI=ASCIZ, DI=cell, AH=attribute. Advance DI. Clobbers AL/SI.
put:
    lodsb
    test al, al
    jz .done
    stosw
    jmp short put
.done:
    ret

; The same for at most CX bytes that may hold control characters.
; SI advances past the copied text.
put_name:
    cmp byte [si], 0
    je .done
    lodsb
    call printable
    stosw
    loop put_name
.done:
    ret

; SI=ASCIZ that ends in the cell before DI. DI=its first cell. Clobbers AL/CX/SI.
put_right:
    call length
    sub di, cx
    sub di, cx
    push di
    call put
    pop di
    ret

; Move the list by [scroll] rows, up if positive, on the display and in
; `previous`. Only a few cells differ after that. Clobbers AX/BX/CX/DX/SI/DI/BP.
scroll_list:
    xor ax, ax
    xchg ax, [scroll]
    test ax, ax
    jz .done
    mov di, previous + 2 * COLS * 2
    mov bp, COLS * 2                 ; step to the next row
    mov dl, 6
    jns .up
    neg ax
    mov di, previous + (LIST_ROWS + 1) * COLS * 2
    neg bp
    inc dx
.up:
    cmp ax, LIST_ROWS
    jae .done
    push ax
    mov ah, dl
    mov bh, INK_TEXT
    mov cx, 2 << 8
    mov dx, (LIST_ROWS + 1) << 8 | (COLS - 1)
    int 10h
    pop ax
    mov bx, ax                       ; new rows
    imul bp
    mov si, di
    add si, ax
    mov dx, LIST_ROWS
    sub dx, bx
.move:
    mov cx, COLS
    push si
    push di
    rep movsw
    pop di
    pop si
    add si, bp
    add di, bp
    dec dx
    jnz .move
.new:
    mov cx, COLS
    mov ax, INK_TEXT << 8 | ' '
    push di
    rep stosw
    pop di
    add di, bp
    dec bx
    jnz .new
.done:
    ret

; BP=attribute << 8 | space, DI=first cell, CX=count.
fill:
    mov ax, bp
    rep stosw
    ret

; INT 10h also mirrors its output to UART, where eight bytes per cursor move
; take longer than the whole page on the display. Drop that mirror while drawing.
; DOS is not called here, so an abort cannot leave the vector behind.
present:
    push es
    xor ax, ax
    mov es, ax
    cli
    push word [es:14h*4]
    push word [es:14h*4+2]
    mov word [es:14h*4], .mute
    mov [es:14h*4+2], cs
    sti
    push es
    push cs
    pop es
    call scroll_list
    mov si, page
    mov di, previous
.next:
    mov cx, previous
    sub cx, si
    shr cx, 1
    jz .done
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
    xor bh, bh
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
    jmp short .next
.done:
    pop es
    mov ax, [current]
    mov [drawn], ax
    cli
    pop word [es:14h*4+2]
    pop word [es:14h*4]
    sti
    pop es
    ret
.mute:
    mov ah, 60h                      ; transmitter ready
    iret
