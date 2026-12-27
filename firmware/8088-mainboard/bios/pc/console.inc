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
    cmp ah, 81h
    je pc_graphics_rect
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
    cmp ah, 0Ah
    je .repeat
    cmp ah, 08h
    je .read
    cmp ah, 06h
    je .window
    cmp ah, 07h
    je .window
    cmp ah, 13h
    je .string
    cmp ah, 05h
    je .page
    cmp ah, 04h
    je .light_pen
    jmp api_error
; AH=05. The display holds page zero only.
.page:
    test al, al
    jnz api_error
    jmp api_return
.light_pen:
    mov byte [ss:bp - 1], 0          ; not triggered
    jmp api_return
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
    ja api_error
    or al, 1                         ; 0 and 2 are 1 and 3 without color burst
    call video_select_text
    jc api_error
    push ds
    xor ax, ax
    mov ds, ax
    mov al, [ss:bp - 2]
    mov [0449h], al
    pop ds
    call pc_text_clear
    cmp byte [es:OS_RUNNING], 0
    je .uart_clear
    call pc_lcd_status
.uart_clear:
    mov si, pc_clear
    call pc_print_rom
    jmp api_board_ok
; The BDA has a cursor for eight pages, only that of page zero is displayed.
.cursor:
    call .page_index
    mov ax, [si]
    mov [ss:bp - 8], ax
    mov ax, [0460h]
    mov [ss:bp - 6], ax
    jmp api_return
.set_cursor:
    call .page_index
    cmp si, 0450h
    je .move
    mov [si], dx
    jmp api_return
.page_index:                         ; BH=page -> DS:SI=cursor in the BDA
    xor ax, ax
    mov ds, ax
    mov al, bh
    and al, 7
    shl ax, 1
    add ax, 0450h
    mov si, ax
    ret
.move:
    call pc_move_cursor
.ok:
    jmp api_return
.shape:
    xor ax, ax
    mov ds, ax
    mov [0460h], cx
    mov dx, [0450h]
    call video_on_page
    jc .ok
    call video_cursor
    jmp api_return
; AH=08, page zero. AL=character, AH=attribute at the cursor.
.read:
    test bh, bh
    jnz api_error
    xor ax, ax
    mov ds, ax
    mov dx, [0450h]
    call video_on_page
    mov ax, 0720h
    jc .cell                         ; blank memory after the page
    call pc_text_cell
    jc api_error
    mov ax, [es:di]
.cell:
    mov [ss:bp - 2], ax
    jmp api_return

; AH=06/07, AL=rows (0 clears), BH=attribute of the new rows, CX=top left,
; DX=bottom right. The window is clipped to the page.
.window:
    cmp byte [es:VIDEO_GRAPHICS], 0
    jne api_error
    xor si, si
    mov ds, si
    cmp dh, [0484h]
    jbe .rows
    mov dh, [0484h]
.rows:
    cmp dl, [044Ah]
    jb .columns
    mov dl, [044Ah]
    dec dl
.columns:
    cmp ch, dh
    ja api_error
    cmp cl, dl
    ja api_error
    mov bl, dh
    sub bl, ch
    cmp al, bl
    jbe .scroll
    xor al, al                       ; nothing of the old window remains
.scroll:
    call video_scroll
    push ax
    push cx
    push dx
    call pc_text_window
    pop dx
    pop cx
    pop ax
    call pc_uart_window
    xor dx, dx
    mov ds, dx
    call video_show_cursor
    jmp .ok

; AH=13, page zero. ES:BP=string of CX characters, DX=position. AL bit 0
; moves the cursor. With bit 1 an attribute follows each character, except
; CR, LF, BS and BEL as on the IBM PC. Otherwise BL is the attribute.
.string:
    cmp byte [es:VIDEO_GRAPHICS], 0
    jne api_error
    cmp al, 4
    jae api_error
    test bh, bh
    jnz api_error
    test cx, cx
    jz .ok
    xor si, si
    mov ds, si
    call video_on_page
    jc api_error
    push word [0450h]
    call pc_move_cursor
    mov al, bl
    call video_attr
    mov bh, bl
    mov si, [ss:bp]
.char:
    mov ds, [ss:bp - 16]
    lodsb
    cmp al, 13
    je .control
    cmp al, 10
    je .control
    cmp al, 8
    je .control
    cmp al, 7
    je .control
    test byte [ss:bp - 2], 2
    jz .symbol
    cmp bh, [si]
    mov bh, [si]
    lea si, [si + 1]                 ; keep ZF
    je .symbol
    push ax
    mov al, bh
    call video_attr
    pop ax
.symbol:
    xor dx, dx
    mov ds, dx
    mov dx, [0450h]
    call pc_text_cell
    jc .shown
    mov ah, bh
    stosw
.shown:
    call video_literal
    cmp al, 32
    jb .next_column
    call pc_putc
.next_column:
    inc dl
    cmp dl, [044Ah]
    jb .advanced
    mov dl, 0
    inc dh
    cmp dh, [0484h]
    jbe .advanced
    mov al, 10                       ; scroll with the attribute of the last cell
    call pc_put
    mov al, 13
.control:
    call pc_put
    jmp short .next_char
.advanced:
    mov [0450h], dx
.next_char:
    loop .char
    mov al, 7
    call video_attr
    pop dx
    test byte [ss:bp - 2], 1
    jz .move                         ; DS=0
    jmp .ok

; AH=09/0A, page zero. Write CP437 cells, clip at end of page and restore the
; cursor on both outputs. 09 sets the attribute, 0A keeps that of each cell.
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
    call video_on_page
    jc .ok                           ; nothing of it is visible
    cmp ah, 0Ah
    je .keep
    call pc_text_repeat
    mov al, bl
    call video_attr
    mov al, [ss:bp - 2]
    jmp .next
.keep:
    mov bx, 0107h                    ; BH=read each cell, BL=attribute on the display
.next:
    test bh, bh
    jz .literal
    call pc_text_cell
    jc .literal
    stosb
    cmp bl, [es:di]
    je .literal
    mov bl, [es:di]
    push ax
    mov al, bl
    call video_attr
    pop ax
.literal:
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
    mov dx, [0450h]
    jmp .move

.putc:
    call pc_put
    jmp api_return

; Teletype. AL=character, BL=graphics ink, ES=state. Text keeps the attribute
; of its cell. Returns DS=0. Clobbers AX/DX/DI.
pc_put:
    xor dx, dx
    mov ds, dx
    mov dx, [0450h]
    call video_on_page
    jnc .visible
    push ax                          ; continue on the last row
    xor dl, dl
    mov dh, [0484h]
    call pc_move_cursor
    pop ax
.visible:
    cmp byte [es:VIDEO_GRAPHICS], 13h
    je .uart_only
    call video_teletype
.uart_only:
    call pc_putc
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
    call pc_text_cell
    jc .stored
    stosb
.stored:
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
    call pc_text_scroll
    jmp .save
.bs:
    test dl, dl
    jz .save
    dec dl
.save:
    mov [0450h], dx
    ret

; The display cannot be read back, so keep a copy of its text page for
; AH=08. Its rows form a ring from TEXT_TOP, a scroll clears just one of them.
; Only a booted OS has this page. The monitor uses the memory otherwise.

; ES=state, DX=row:column -> DI=cell. CF=1 in the monitor and in graphics.
pc_text_cell:
    cmp byte [es:VIDEO_GRAPHICS], 0
    jne .none
    cmp byte [es:OS_RUNNING], 0
    je .none
    push ax
    push dx
    mov al, dh
    add al, [es:TEXT_TOP]
    cmp al, VIDEO_ROWS
    jb .row
    sub al, VIDEO_ROWS
.row:
    mov ah, TEXT_ROW
    mul ah
    xor dh, dh
    shl dx, 1
    add ax, dx
    add ax, TEXT_PAGE
    mov di, ax
    pop dx
    pop ax
    clc
    ret
.none:
    stc
    ret

; AL=character, BL=attribute, CX=count, DX=cursor, DS=0, ES=state. Clip at the
; end of the page. Clobbers AH/DI.
pc_text_repeat:
    push bx
    push cx
    push dx
    mov ah, bl
.row:
    call pc_text_cell
    jc .done
    xor bh, bh
    mov bl, [044Ah]
    sub bl, dl                       ; cells left on this row
    cmp bx, cx
    jbe .run
    mov bx, cx
.run:
    sub cx, bx
    xchg bx, cx
    rep stosw
    mov cx, bx
    jcxz .done
    xor dl, dl
    inc dh
    cmp dh, VIDEO_ROWS
    jb .row
.done:
    pop dx
    pop cx
    pop bx
    ret

; Scroll the page for a teletype cursor DX in the last row. The new row takes
; the attribute under the cursor. Clobbers AX/DI.
pc_text_scroll:
    call pc_text_cell
    jc .done
    push cx
    push dx
    mov ch, [es:di + 1]
    xor dx, dx
    call pc_text_cell
    pop dx
    mov al, [es:TEXT_TOP]
    inc al
    cmp al, VIDEO_ROWS
    jb .top
    xor al, al
.top:
    mov [es:TEXT_TOP], al
    mov ah, ch
    mov cx, TEXT_ROW / 2
    call pc_text_clear.fill
    pop cx
.done:
    ret

; Same input as video_scroll. Clobbers AX/BX/CX/DX/SI/DI/DS.
pc_text_window:
    push es
    pop ds
    mov bl, dl
    sub bl, cl
    inc bx                           ; BL=cells in a row
    mov dl, cl                       ; DL=left column
    mov cl, dh
    sub cl, ch
    inc cx                           ; CL=rows left
    cmp ah, 6
    mov ah, 1                        ; AH=step, AL=signed distance to the source
    je .up
    neg ah
    jmp short .start                 ; begin with the bottom row in DH
.up:
    mov dh, ch
.start:
    mov ch, cl
    sub ch, al                       ; CH=rows to move, the rest is new
    test al, al
    jnz .distance
    mov ch, al
.distance:
    test ah, ah
    jns .row
    neg al
.row:
    call pc_text_cell
    jc .done
    push cx
    test ch, ch
    mov ch, 0
    mov cl, bl
    jz .new
    push di
    add dh, al
    call pc_text_cell
    sub dh, al
    mov si, di
    pop di
    rep movsw
    pop cx
    dec ch
    jmp short .next
.new:
    push ax
    mov ah, bh
    mov al, ' '
    rep stosw
    pop ax
    pop cx
.next:
    add dh, ah
    dec cl
    jnz .row
.done:
    ret

; ES=state. Clobbers AX/CX/DI.
pc_text_clear:
    cmp byte [es:OS_RUNNING], 0
    je .done
    mov byte [es:TEXT_TOP], 0
    mov di, TEXT_PAGE
    mov cx, VIDEO_ROWS * TEXT_ROW / 2
    mov ah, 7
.fill:
    mov al, ' '
    rep stosw
.done:
    ret

; Mirror a scrolled window of full width through the scroll region of the
; terminal. It has no equivalent for part of a row. Input as video_scroll.
; Clobbers AX/DX/SI/DS.
pc_uart_window:
    test cl, cl
    jnz .done
    xor si, si
    mov ds, si
    inc dx
    cmp dl, [044Ah]
    jne .done
    push ax
    mov dl, dh
    mov dh, ch
    mov ah, 'r'
    call pc_uart_pair
    mov al, 27
    call pc_putc
    mov al, '['
    call pc_putc
    pop ax
    push ax
    test al, al
    jnz .rows
    mov al, VIDEO_ROWS
.rows:
    call pc_decimal_pair
    pop ax
    mov al, 'S'
    cmp ah, 6
    je .up
    inc ax                           ; T
.up:
    call pc_putc
    push cs
    pop ds
    mov si, pc_region
    call pc_print_rom
    xor dx, dx
    mov ds, dx
    mov dx, [0450h]                  ; setting a region moves the cursor
    call video_on_page
    jnc pc_uart_cursor
.done:
    ret
pc_region: db 27, '[r', 0

; DX=new cursor, DS=0. Outside the page the cursor is hidden. Clobbers AX.
pc_move_cursor:
    push dx
    xchg dx, [0450h]
    call video_on_page
    pop dx
    jc .shape                        ; it was hidden
    call video_on_page
    jc .shape
    call video_position
    jmp short pc_uart_cursor
.shape:
    call video_show_cursor
    call video_on_page
    jc pc_uart_window.done
; DX=row:column. Clobbers AX.
pc_uart_cursor:
    mov ah, 'H'
; ESC [ DH+1 ; DL+1 AH
pc_uart_pair:
    push ax
    mov al, 27
    call pc_putc
    mov al, '['
    call pc_putc
    mov al, dh
    inc ax
    call pc_decimal_pair
    mov al, ';'
    call pc_putc
    mov al, dl
    inc ax
    call pc_decimal_pair
    pop ax
    mov al, ah
    jmp pc_putc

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
