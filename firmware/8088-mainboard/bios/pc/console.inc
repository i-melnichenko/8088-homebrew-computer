; CF=1 only after the explicit disk boot handoff.
pc_is_booted:
    push es
    push ax
    LOAD_BANK ax
    mov es, ax
    cmp byte [es:PC_MODE], 1
    pop ax
    pop es
    je .yes
    clc
    ret
.yes:
    stc
    ret

; INT 10h PC boot console: teletype and essential mode/cursor queries.
; Full CGA/video RAM emulation is deliberately not advertised.
pc_video:
    cmp ah, 80h
    je pc_graphics_span
    cmp ah, 0Bh
    je pc_graphics_palette
    cmp ah, 0Ch
    je pc_graphics_pixel
    cmp ah, 0Eh
    je .putc
    cmp ah, 0Fh
    je .mode
    cmp ah, 00h
    je .clear
    cmp ah, 03h
    je .cursor
    cmp ah, 02h
    je .set_cursor
    cmp ah, 01h
    je .shape
    cmp ah, 09h
    je .repeat
    jmp api_error
.mode:
    xor ax, ax
    mov ds, ax
    mov ax, [0449h]                  ; AL=mode, AH=columns (low byte)
    mov [ss:bp - 2], ax
    mov byte [ss:bp - 3], 0
    jmp api_return
.clear:
    cmp al, 13h
    je pc_graphics_start
    cmp al, 4
    je pc_graphics_start
    cmp al, VIDEO_80
    je .reset
    cmp al, VIDEO_40
    jne api_error
.reset:
    call video_select_text
    jc api_error
    cmp byte [es:OS_RUNNING], 0
    je .uart_clear
    call pc_lcd_status
.uart_clear:
    mov si, pc_clear
    call pc_print_rom
    jmp api_board_ok
.cursor:
    xor ax, ax
    mov ds, ax
    mov ax, [0450h]
    mov [ss:bp - 8], ax
    mov word [ss:bp - 6], 0607h
    jmp api_return
.set_cursor:
    test bh, bh
    jnz api_error
    xor ax, ax
    mov ds, ax
    cmp dh, [0484h]
    ja api_error
    cmp dl, [044Ah]
    jae api_error
    call video_position
    mov [0450h], dx
.uart_cursor:
    push dx
    mov al, 27
    call pc_putc
    mov al, '['
    call pc_putc
    pop dx
    push dx
    mov al, dh
    inc al
    call pc_decimal_pair
    mov al, ';'
    call pc_putc
    pop dx
    mov al, dl
    inc al
    call pc_decimal_pair
    mov al, 'H'
    call pc_putc
.ok:
    jmp api_return
.shape:
    call video_cursor
    jmp api_return

; AH=09, page zero. Write CP437 cells with a full foreground/background
; attribute, clip at end of page and restore the cursor on both outputs.
.repeat:
    cmp byte [es:VIDEO_GRAPHICS], 0
    jne api_error
    cmp byte [es:VIDEO_ACTIVE], 0
    je api_error
    test bh, bh
    jnz api_error
    or cx, cx
    jz .ok
    xor dx, dx
    mov ds, dx
    mov dx, [0450h]
    push dx
    mov al, bl
    call video_attr
    mov al, [ss:bp - 2]
.next:
    call video_literal
    cmp al, 32
    jb .glyph
    call pc_putc
.glyph:
    inc dl
    cmp dl, [044Ah]
    jb .more
    xor dl, dl
    inc dh
    cmp dh, [0484h]
    ja .restored
.more:
    loop .next
.restored:
    mov al, 7
    call video_attr
    pop dx
    call video_position
    jmp .uart_cursor

.putc:
    cmp byte [es:VIDEO_GRAPHICS], 13h
    je .uart_only
    call video_teletype
.uart_only:
    call pc_putc
    xor dx, dx
    mov ds, dx
    mov dx, [0450h]
    cmp al, 13
    je .cr
    cmp al, 10
    je .lf
    cmp al, 8
    je .bs
    cmp al, 7
    je .save
    cmp byte [es:VIDEO_ACTIVE], 0
    jne .advance
    cmp al, 32
    jb .save
.advance:
    inc dl
    cmp dl, [044Ah]
    jb .save
.cr:
    xor dl, dl
    cmp al, 13
    je .save
.lf:
    inc dh
    cmp dh, [0484h]
    jbe .save
    mov dh, [0484h]
    jmp .save
.bs:
    test dl, dl
    jz .save
    dec dl
.save:
    mov [0450h], dx
    jmp api_return

pc_decimal_pair:
    aam
    add ax, 3030h
    push ax
    mov al, ah
    call pc_putc
    pop ax
    jmp pc_putc

pc_print_rom:
    lodsb
    test al, al
    jz .done
    call pc_putc
    jmp pc_print_rom
.done:
    ret

; AL byte, ES=BIOS state. Avoid entering the full interrupt handler
; twice per character. Preserve INT 14h hooks and its timeout paths.
pc_putc:
    push ax
    push dx
    push ds
    xor dx, dx
    mov ds, dx
    cmp word [BIOS_INT_SERIAL * 4], api_serial
    jne .hook
    cmp word [BIOS_INT_SERIAL * 4 + 2], ROM_SEGMENT
    jne .hook
    pop ds
    cmp byte [es:API_HOST_MODE], 2
    je .terminal
    mov ah, al
    mov dx, UART_LSR
    in al, dx
    test al, UART_LSR_THR_EMPTY
    mov al, ah
    jz .slow
    mov dx, UART_THR
    out dx, al
    jmp short .done
.terminal:
    ; host_poll needs DS=ROM, including cursor/repeat calls with DS=0.
    push ds
    push cs
    pop ds
    call host_poll
    pop ds
    cmp byte [es:API_HOST_MODE], 2
    jne .done                       ; detached during the poll
    cmp byte [es:TERMINAL_COUNT], TERMINAL_CAPACITY
    jae .slow
    push bx
    xor bx, bx
    mov bl, [es:TERMINAL_COUNT]
    mov [es:TERMINAL_QUEUE + bx], al
    inc byte [es:TERMINAL_COUNT]
    pop bx
    jmp short .done
.hook:
    pop ds
.slow:
    mov ah, 1
    xor dx, dx
    int 14h
.done:
    pop dx
    pop ax
    ret
pc_clear: db 27, '[2J', 27, '[H', 0
