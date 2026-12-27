; Full-width image list. BL=row, ES:DI=blank UI_LINE.
; Name on the left, one tag on the right. The bar spans the screen.
ui_list:
    sub bl, UI_FIRST_ROW
    jb ui_skip
    cmp bl, [es:SD_COUNT]
    jae ui_skip
    add di, 3
    call sd_copy_name
    call drive_status                ; does this drive hold the same file?
    test al, al
    jz .row
    mov si, UI_LINE + 3
.compare:
    inc bx
    mov al, [ss:bx]
    test al, al
    jz .end
    cmp al, [es:si]
    jne .row
    inc si
    jmp short .compare
.end:
    cmp si, di
    jne .row
    mov si, ui_mounted
    mov di, UI_LINE + VIDEO_COLS - 1
    call ui_right
    mov byte [es:di-1], UI_TOGGLE
    mov byte [es:UI_INK_XOR], UI_TEXT ^ UI_VALUE
.row:
    call ui_choice
    jmp ui_wide
ui_skip:
    ret

ui_mounted: db 'mounted',0
