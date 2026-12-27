; Shared by the ROM monitor and the independent RAM updater. DS=CS,
; ES=state. Compose one row in UI_LINE, then send it in eight-cell bursts.
UI_BOTTOM     equ VIDEO_ROWS - 1
; Monitor theme, shared with debugger.h and ota_panel.h on the module.
; The high nibble is the background, the low nibble is ink.
UI_TEXT       equ 70h                ; labels and prose, also clears the page
UI_VALUE      equ 71h
UI_ERROR      equ 74h
UI_RULE       equ 78h
UI_SELECT     equ 1Fh
UI_BAR        equ 1Fh
UI_KEY        equ 1Eh                ; keys and running state on a bar
UI_ALERT      equ 4Fh
UI_PASS       equ 2Fh
UI_POINTER    equ 10h
; A space that switches between the two colors of a row. Text never uses
; bit 7, so CP437 rules and blocks remain literal glyphs.
UI_TOGGLE     equ 0A0h
UI_VRULE      equ 0B3h
UI_HRULE      equ 0C4h

UI_BODY_WIDTH equ VIDEO_COLS - 2

; AL=row -> BL=row, DI=blank UI_LINE. Clobbers AL/CX.
ui_blank:
    mov byte [es:UI_INK_XOR], 0
    mov bl, al
    mov di, UI_LINE
    mov cx, VIDEO_COLS
    mov al, ' '
    rep stosb
    mov di, UI_LINE
    ret

; DL=column, AL=attribute, UI_ROW and UI_LENGTH set. Continue at ui_burst
; until UI_LENGTH reaches zero. Clobbers AX/BX/CX/DX.
ui_paint:
    mov dh, [es:UI_ROW]
    call video_position
    mov [es:UI_INK], al
    call video_attr
    mov byte [es:UI_OFFSET], 0
ui_burst:
    xor bx, bx
    mov bl, [es:UI_OFFSET]
    mov cx, 8
.cell:
    mov al, [es:UI_LINE + bx]
    mov ah, [es:UI_INK]
    cmp al, UI_TOGGLE
    jne .rule
    mov al, ' '
    xor ah, [es:UI_INK_XOR]
    jmp short .color
.rule:
    cmp al, UI_VRULE
    je .dim
    cmp al, UI_HRULE
    jne .color
.dim:
    mov ah, UI_RULE
.color:
    cmp ah, [es:UI_INK]
    je .emit
    mov [es:UI_INK], ah
    xchg al, ah
    push ax
    call video_attr
    pop ax
    mov al, ah
.emit:
    call video_literal
    inc bl
    cmp bl, [es:UI_LENGTH]
    je .sent
    loop .cell
    mov [es:UI_OFFSET], bl
    ret
.sent:
    mov byte [es:UI_LENGTH], 0
    ret

; DS:SI = bounded, NUL-terminated string. Advance ES:DI past the
; copied text. The caller reserves space in UI_LINE. Clobbers AL and SI.
ui_copy:
    lodsb
    test al, al
    jz .end
    stosb
    jmp short ui_copy
.end:
    ret

; DS:SI = non-empty string. Copy it to end just before ES:DI and
; return DI at its first character. Clobbers AL/CX/SI.
ui_right:
    mov cx, si
.end:
    lodsb
    test al, al
    jnz .end
    dec si
.copy:
    dec si
    dec di
    mov al, [si]
    mov [es:di], al
    cmp si, cx
    ja .copy
    ret

; AH=bar color, SI=badge. The title is already in UI_LINE.
ui_badge:
    lodsb                            ; badge color, then its text
    xor al, ah
    mov [es:UI_INK_XOR], al
    mov di, UI_LINE + VIDEO_COLS
    call ui_right
    mov byte [es:di], UI_TOGGLE
    mov al, ah
ui_wide:
    mov byte [es:UI_LENGTH], VIDEO_COLS
    xor dl, dl
    ret

ui_badge_error:   db UI_ALERT,' ERROR ',0
%ifdef RAM_FLASHER
ui_badge_busy:    db UI_KEY,' BUSY ',0
ui_badge_ready:   db UI_KEY,' READY ',0
ui_badge_done:    db UI_PASS,' DONE ',0
%endif

; SI=left label, BX=right value in DS, AL=value color.
ui_pair:
    mov ah, al
    call ui_copy
    mov si, bx
    mov di, UI_LINE + UI_BODY_WIDTH
    call ui_right
    mov al, ah
; DI points to the first character in the colored value.
ui_value:
    mov byte [es:di-1], UI_TOGGLE
    xor al, UI_TEXT
    mov [es:UI_INK_XOR], al
    mov al, UI_TEXT
ui_body:
    mov byte [es:UI_LENGTH], UI_BODY_WIDTH
    mov dl, 1
    ret

; SI=uppercase section name. The thin rule fills the rest of the row.
ui_caption:
    call ui_copy
    inc di
    mov cx, UI_LINE + UI_BODY_WIDTH
    sub cx, di
    mov al, UI_HRULE
    rep stosb
    mov al, UI_TEXT
    jmp short ui_body

; AL=0..100. Write decimal digits ending at ES:DI.
ui_decimal:
    xor ah, ah
    mov bl, 10
.digit:
    div bl
    add ah, '0'
    mov [es:di], ah
    dec di
    xor ah, ah
    test al, al
    jnz .digit
    ret
