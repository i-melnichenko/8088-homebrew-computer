; Differential 80x25 display for QB. The ROM owns session setup and
; keyboard arbitration. Only stream video between complete BIOS commands.
TFT_PORT    equ 0C0h
TFT_ACK     equ 0D5h
TFT_HOLD    equ 0E057h
TFT_PRESENT equ 0E058h
TFT_ATTR    equ 0A0h
TFT_GLYPH   equ 0C0h
TFT_MOVE    equ 0E0h

; AH=operation, AL=byte. Two tagged strobes as in ROM smart_send_word.
; Preserve BX, DX, SI, DI. CF on timeout. Never repeat an OUT on slow ACK.
tft_word:
    push ax
    mov cl, 4
    shr al, cl
    or al, ah
    mov ah, 7Fh
    call .strobe
    pop ax
    jc .done
    and al, 0Fh
    or al, 90h
    mov ah, TFT_ACK
.strobe:
    out TFT_PORT, al
    mov cx, 5000
.wait:
    in al, TFT_PORT
    cmp al, ah
    jne .again
    in al, TFT_PORT
    cmp al, ah
    je .done
.again:
    loop .wait
    stc
.done:
    ret

; DH:DL=row:column. The upper 40 columns use 80h..A7h.
tft_position:
    mov al, dl
    cmp al, 40
    jb .column
    add al, 80h - 40
.column:
    mov ah, TFT_MOVE
    call tft_word
    jc .done
    mov al, dh
    add al, 40
    mov ah, TFT_MOVE
    jmp short tft_word
.done:
    ret

; The ROM finishes a pending keyboard request before a video command.
; Restore the existing cursor so the BIOS and display stay in sync.
; Clobbers AX, BX and DX, returning the cursor in DX.
sync_cursor:
    mov byte [cs:painting], 1
    xor bx, bx
    mov ah, 3
    int 10h
    mov ah, 2
    int 10h
    mov byte [cs:painting], 0
    ret

; Called from the keyboard hook. Preserve all registers. Empty polls
; do not touch the display or disturb an outstanding keyboard request.
retry_polls db 0
idle_polls db 0
paint:
    cmp byte [cs:retry_polls], 0
    je .ready
    dec byte [cs:retry_polls]
    ret
.ready:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push ds
    push es
    push cs
    pop ds
    push cs
    pop es
    cld
    mov si, page
    mov di, previous
    cmp byte [dirty], 0
    jne .begin
    mov cx, CELLS
    repe cmpsw
    jne .change
    ; Poll the keyboard between full RAM comparisons on an idle 8088.
    mov byte [idle_polls], 3
    jmp .done
.change:
    sub si, 2
    sub di, 2
.begin:
    ; Reassert the current cursor through the ROM before using C0h.
    ; This drains any key in flight and leaves the BIOS ready for 60h.
    call sync_cursor
    in al, TFT_PORT
    cmp al, TFT_ACK
    je .connected
    ; A keyboard watchdog may already be reconnecting. RESUME keeps
    ; the last text page and we haven't written any cells yet. Leave
    ; the editor diff pending. The runtime can write outside our page.
    cmp byte [running], 0
    jne .failed
    jmp .wait_link
.connected:
    push dx
    mov ax, TFT_HOLD
    call tft_word
    jc .abort
    mov bh, [si+1]
    not bh
.position:
    mov ax, si
    sub ax, page
    mov bl, COLS * 2
    div bl
    mov dh, al
    mov dl, ah
    shr dl, 1
    call tft_position
    jc .abort
.write:
    lodsw
    stosw
    cmp ah, bh
    je .glyph
    mov bh, ah
    push ax
    mov al, bh
    mov ah, TFT_ATTR
    call tft_word
    pop ax
    jc .abort
.glyph:
    mov ah, TFT_GLYPH
    call tft_word
    jc .abort
    cmp si, previous
    je .finish
    cmp byte [dirty], 0
    jne .write
    mov ax, [si]
    cmp ax, [di]
    jne .write
    mov cx, previous
    sub cx, si
    shr cx, 1
    repe cmpsw
    je .finish
    sub si, 2
    sub di, 2
    jmp short .position
.finish:
    pop dx
    mov ax, (TFT_ATTR << 8) | 7
    call tft_word
    jc .recover
    call tft_position
    jc .recover
    mov ax, TFT_PRESENT
    call tft_word
    jc .recover
    mov byte [dirty], 0
    jmp short .done
.abort:
    pop dx
.recover:
    ; Let the ROM detect a lost link. On reconnect RESUME releases
    ; HOLD, and the next full snapshot repairs any partial transfer.
    call sync_cursor
.failed:
    mov byte [dirty], 1
.wait_link:
    mov byte [retry_polls], 16
.done:
    pop es
    pop ds
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    ret
