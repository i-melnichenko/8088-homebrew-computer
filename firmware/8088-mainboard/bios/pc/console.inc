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
    mov ax, 5003h
    cmp byte [es:SMART_VIDEO], 0
    je .report
    mov ax, (TFT_COLS << 8) | 1
    cmp byte [es:SMART_GRAPHICS], 0
    je .report
    mov al, [es:SMART_GRAPHICS]
.report:
    mov [ss:bp - 2], ax
    mov byte [ss:bp - 3], 0
    jmp api_return
.clear:
    cmp al, 13h
    je pc_graphics_start
    cmp al, 4
    je pc_graphics_start
    cmp al, 3                      ; existing OS clear-screen request
    je .reset
    cmp al, 1
    jne api_error
    cmp byte [es:SMART_VIDEO], 0
    je api_error
.reset:
    mov byte [es:SMART_GRAPHICS], 0
    mov ax, (TFT_CONTROL << 8) | TFT_CLEAR
    call smart_video_send
    call pc_lcd_status
    mov si, pc_clear
    call pc_print_rom
    xor ax, ax
    mov ds, ax
    mov word [0450h], 0
    cmp byte [es:SMART_VIDEO], 0
    je api_return
    mov byte [0449h], 1
    mov word [044Ch], TFT_COLS * TFT_ROWS * 2
    mov byte [0484h], TFT_ROWS - 1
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
    call smart_video_position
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
    mov ax, (TFT_CONTROL << 8) | TFT_HIDE
    test ch, 20h
    jnz .visibility
    inc al
.visibility:
    call smart_video_send
    jmp api_return

; AH=09, page zero. Write CP437 cells with a full foreground/background
; attribute, clip at end of page and restore the cursor on both outputs.
.repeat:
    cmp byte [es:SMART_GRAPHICS], 0
    jne api_error
    cmp byte [es:SMART_VIDEO], 0
    je api_error
    test bh, bh
    jnz api_error
    or cx, cx
    jz .ok
    xor dx, dx
    mov ds, dx
    mov dx, [0450h]
    push dx
    mov ah, TFT_ATTR
    mov al, bl
    call smart_video_send
    mov al, [ss:bp - 2]
    mov ah, TFT_LITERAL
.next:
    call smart_video_send
    cmp al, 32
    jb .glyph
    call pc_putc
.glyph:
    inc dl
    cmp dl, TFT_COLS
    jb .more
    xor dl, dl
    inc dh
    cmp dh, TFT_ROWS
    jae .restored
.more:
    loop .next
.restored:
    mov ax, (TFT_ATTR << 8) | 7
    call smart_video_send
    pop dx
    call smart_video_position
    jmp .uart_cursor

.putc:
    cmp byte [es:SMART_GRAPHICS], 13h
    je .uart_only
    cmp byte [es:SMART_GRAPHICS], 0
    je .text
    push ax
    mov al, bl
    and al, 3
    or al, 50h
    mov ah, TFT_CONTROL
    call smart_video_send
    pop ax
.text:
    mov ah, TFT_TEXT
    call smart_video_send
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
    cmp byte [es:SMART_VIDEO], 0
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

; LCD remains a board status display while the OS owns the UART console.
pc_lcd_status:
    push ax
    push si
    mov al, LCD_LINE1
    mov si, pc_lcd_title
    call lcd_write_line
    mov al, LCD_LINE2
    mov si, pc_lcd_console
    cmp byte [es:SMART_VIDEO], 0
    je .console
    mov si, pc_lcd_video
.console:
    call lcd_write_line
    mov si, pc_lcd_disk_readonly
    RUNTIME_ENTER
    cmp byte [es:PC_SD], 0
    je .uart_disk
    mov si, pc_lcd_sd
    cmp byte [es:PC_WRITABLE], 1
    jne .sd_mode
    mov si, pc_lcd_sd_writable
.sd_mode:
    RUNTIME_LEAVE
    jmp short .disk
.uart_disk:
    cmp byte [es:PC_WRITABLE], 1
    RUNTIME_LEAVE
    jne .disk
    mov si, pc_lcd_disk_writable
.disk:
    mov al, LCD_LINE3
    call lcd_write_line
    mov al, LCD_LINE4
    RUNTIME_ENTER
    cmp byte [es:PC_SD], 1
    RUNTIME_LEAVE
    je .filename
    mov si, pc_lcd_blank
    call lcd_write_line
    jmp short .done
.filename:
    push ds
    push es
    pop ds
    mov si, SD_FILENAME
    call lcd_write_line
    pop ds
.done:
    pop si
    pop ax
    ret
pc_lcd_title: db 'OPERATING SYSTEM', 0
pc_lcd_video: db 'TFT + UART 40X30', 0
pc_lcd_console: db 'UART CONSOLE 80X25', 0
pc_lcd_sd: db 'MICROSD A: READ ONLY', 0
pc_lcd_sd_writable: db 'MICROSD A: READ/WR', 0
pc_lcd_disk_readonly: db 'DISK A: READ ONLY', 0
pc_lcd_disk_writable: db 'DISK A: READ/WRITE', 0
pc_lcd_blank: db 0
