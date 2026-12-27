; Host-driven 40x25 status page. DS=CS (RAM), ES=state, DF clear.
; Run one burst between UART polls. May clobber all general registers.
; An arriving packet queues another snapshot without tearing this frame.
eeprom_video_step:
    cmp byte [es:VIDEO_ACTIVE], 0
    jne .online
    dec word [flash_probe]
    jnz .return
    mov word [flash_probe], 1024
    call video_text_start
    jc .return
    mov byte [es:VIDEO_ACTIVE], 1
    mov byte [es:UI_LENGTH], 0
    mov byte [flash_map_rows], 0Fh
    mov si, flash_page
    mov al, UI_NEW
    jmp short .begin
.online:
    call video_menu_ready
    jnz .return
    cmp byte [es:UI_LENGTH], 0
    jne ui_burst
    mov si, [flash_cursor]
    test si, si
    jnz .row
    cmp byte [eeprom_dirty], 0
    je .return
    ; Most packets change a single map row. A skipped boundary, a
    ; restart or a reconnect repaints all four rows.
    mov ax, [eeprom_next]
    mov dx, [flash_written_bytes]
    call flash_mark_rows
    mov ax, [eeprom_read_next]
    mov dx, [flash_read_bytes]
    call flash_mark_rows
    mov si, flash_state_rows
    mov ax, [eeprom_status]
    cmp ax, eeprom_screen_write_failed
    je .failure
    cmp word [flash_status], eeprom_screen_write_failed
    je .failure
    cmp ax, [flash_status]
    jne .update
    mov si, flash_progress_rows
    jmp short .update
.failure:
    mov byte [flash_map_rows], 0Fh  ; show or remove the failed cell
.update:
    mov al, UI_UPDATE
.begin:
    mov [flash_cursor], si
    mov byte [eeprom_dirty], 0
    mov bx, [eeprom_status]
    mov [flash_status], bx
    mov bx, [eeprom_failed_at]
    and bx, 0FC00h
    mov [flash_failed_cell], bx
    mov bx, [eeprom_first]
    mov [flash_first], bx
    mov bx, [eeprom_last]
    mov [flash_last], bx
    mov bx, [eeprom_next]
    mov [flash_written_bytes], bx
    mov bx, [eeprom_read_next]
    mov [flash_read_bytes], bx
    jmp video_menu_begin
.return:
    ret
.row:
    lodsb
    cmp al, 0FFh
    je .present
    mov [es:UI_ROW], al
    call ui_blank
    lodsw
    mov [flash_cursor], si
    mov bx, [flash_status]
    call ax
    cmp byte [es:UI_LENGTH], 0
    je .return
    jmp ui_paint
.present:
    mov word [flash_cursor], 0
    jmp video_menu_end

; AX=new byte count, DX=previous. Each row represents 8 KiB.
; Clobbers AX/CX/DX. flash_grid consumes the bits in row order.
flash_mark_rows:
    xor dx, ax
    jz .done
    test dx, 0E000h
    jnz .all
    mov cl, 13
    shr ax, cl
    mov cl, al
    mov al, 1
    shl al, cl
    or [flash_map_rows], al
    ret
.all:
    mov byte [flash_map_rows], 0Fh
.done:
    ret

flash_map_rows:      db 0
flash_probe:         dw 1
flash_cursor:        dw 0
flash_status:        dw 0
flash_failed_cell:   dw 0
flash_first:         dw 0
flash_last:          dw 0
flash_written_bytes: dw 0
flash_read_bytes:    dw 0

; Row number and composer. The updater has no local keys.
flash_page:
    db 7
    dw flash_map_caption
    db UI_BOTTOM
    dw flash_footer
flash_state_rows:
    db 0
    dw flash_title
    db 2
    dw flash_status_row
    db 20
    dw flash_hint
    db 22
    dw flash_power
flash_progress_rows:
    db 4
    dw flash_block
    db 18
    dw flash_write_key
    db 18
    dw flash_read_key
    db 9
    dw flash_grid
    db 11
    dw flash_grid
    db 13
    dw flash_grid
    db 15
    dw flash_grid
    db 0FFh

flash_title:
    inc di
    mov si, .title
    call ui_copy
    mov si, [bx+STATUS_BADGE]
    mov ah, UI_BAR
    jmp ui_badge
.title: db 'BIOS UPDATE', 0

flash_footer:
    mov al, UI_BAR
    jmp ui_wide

flash_status_row:
    mov si, .label
    mov al, UI_VALUE
    cmp word [bx+STATUS_BADGE], ui_badge_error
    jne .value
    mov al, UI_ERROR
.value:
    mov bx, [bx+STATUS_TEXT]
    jmp ui_pair
.label: db 'Status', 0

flash_block:
    mov si, .label
    cmp word [flash_first], 0FFFFh
    jne .valid
    mov bx, .none
    mov al, UI_VALUE
    jmp ui_pair
.valid:
    call ui_copy
    mov di, UI_LINE + UI_BODY_WIDTH - 13
    push di
    mov ax, [flash_first]
    call .address
    inc di
    mov al, '-'
    stosb
    inc di
    mov ax, [flash_last]
    call .address
    pop di
    mov al, UI_VALUE
    jmp ui_value
.address:
    mov byte [es:di], 'F'
    inc di
    add ax, 8000h
    jmp eeprom_screen_hex16
.label: db 'Last block', 0
.none:  db '-', 0

flash_map_caption:
    mov si, .caption
    call ui_caption
    mov di, UI_LINE + UI_BODY_WIDTH
    mov si, .scale
    call ui_right
    mov byte [es:di], UI_TOGGLE
    mov byte [es:UI_INK_XOR], UI_RULE ^ UI_TEXT
    mov al, UI_TEXT
    ret
.caption: db 'EEPROM MAP', 0
.scale:   db ' 1 KiB per cell', 0

; Eight 1 KiB cells per row. Three glyphs fill from left to right.
; Only a complete contiguous read of the cell turns it green. The host
; checks the image digest separately and does not report it to the board.
FLASH_READ_INK equ 72h
flash_grid:
    shr byte [flash_map_rows], 1
    jnc .skip
    mov al, [es:UI_ROW]
    sub al, 9
    mov cl, 12
    xor ah, ah
    shl ax, cl                     ; relative row start: 0000..6000
    mov bp, ax
    call flash_block.address
    inc di
    mov byte [es:UI_INK_XOR], UI_VALUE ^ FLASH_READ_INK
    mov dl, UI_VALUE               ; DL=previous cell color, DH=current
    mov si, 8
.cell:
    cmp word [flash_status], eeprom_screen_write_failed
    jne .normal
    cmp bp, [flash_failed_cell]
    jne .normal
    ; A failed write invalidates readback. This row uses red and blue.
    mov byte [es:UI_INK_XOR], UI_VALUE ^ UI_ERROR
    mov dl, UI_ERROR
    mov ax, (0DBh << 8) | UI_TOGGLE
    stosw
    mov ax, (0DBh << 8) | '!'
    stosw
    add bp, 1024
    jmp short .next
.normal:
    ; Scale the written part of this cell to three characters.
    mov ax, [flash_written_bytes]
    sub ax, bp
    jnc .written
    xor ax, ax
.written:
    add bp, 1024
    mov dh, UI_VALUE
    cmp bp, [flash_read_bytes]
    jbe .read
    cmp ax, 1024
    jb .ink
    jmp short .full
.read:
    mov dh, FLASH_READ_INK
.full:
    mov ax, 1024
.ink:
    cmp dh, dl
    je .gap
    mov byte [es:di], UI_TOGGLE
    mov dl, dh
.gap:
    inc di
    mov bx, ax
    shl ax, 1
    add bx, ax
    mov cx, 3
.tile:
    mov al, 0B0h                   ; light shade for unwritten space
    cmp bx, 1024
    jb .partial
    mov al, 0DBh                   ; solid block
    sub bx, 1024
    jmp short .emit
.partial:
    test bx, bx
    jz .emit
    mov al, 0B1h                   ; half shade for a write in progress
    xor bx, bx
.emit:
    stosb
    loop .tile
.next:
    dec si
    jnz .cell
    mov al, UI_VALUE
    jmp ui_body
.skip:
    ret

; The two halves of the key have independent swatches and exact percentages.
flash_write_key:
    mov si, .label
    mov ax, [flash_written_bytes]
    mov bx, (UI_VALUE << 8) | 1
    jmp short flash_key
.label: db 'Written', 0
flash_read_key:
    mov si, .label
    mov ax, [flash_read_bytes]
    mov bx, (FLASH_READ_INK << 8) | 21
    jmp short flash_key
.label: db 'Read back', 0

; BH=cell color, BL=column, AX=byte count, DS:SI=label.
flash_key:
    push bx
    mov cx, 100
    mul cx
    mov cx, 8000h
    div cx
    push ax
    mov ax, 0DBDBh
    stosw
    mov al, UI_TOGGLE
    stosb
    call ui_copy
    mov byte [es:UI_LINE + 17], '%'
    mov di, UI_LINE + 16
    pop ax
    call ui_decimal
    pop ax
    mov dl, al
    mov al, ah
    xor ah, UI_TEXT
    mov [es:UI_INK_XOR], ah
    mov byte [es:UI_LENGTH], 18
    ret

flash_hint:
    mov si, [bx+STATUS_HINT]
    call ui_copy
    mov al, UI_TEXT
    jmp ui_body

flash_power:
    cmp bx, eeprom_screen_read_done
    jne .warn
    mov si, .restart
    call ui_copy
    mov al, UI_TEXT
    jmp ui_body
.warn:
    mov si, .power
    call ui_copy
    mov al, UI_ERROR
    jmp ui_body
.power:   db 'Keep power on. Do not reset.', 0
.restart: db 'Restart only after verification.', 0

flash_waiting:       db 'Waiting for host', 0
flash_reading:       db 'Reading EEPROM', 0
flash_read_done:     db 'Read complete', 0
flash_writing:       db 'Writing BIOS', 0
flash_written:       db 'Write complete', 0
flash_incomplete:    db 'Write incomplete', 0
flash_failed:        db 'Write failed', 0
flash_bad_read:      db 'Invalid read', 0
flash_bad_write:     db 'Invalid write', 0
flash_bad_request:   db 'Invalid request', 0
flash_blocked:       db 'Command unavailable', 0
flash_reset_blocked: db 'Reset blocked', 0
flash_start:         db 'The host controls the transfer.', 0
flash_serial:        db 'Keep the serial cable connected.', 0
flash_check:         db 'Check the result on the host.', 0
flash_verify:        db 'Verify the image on the host.', 0
flash_switch:        db 'Check the ROM write switch (SW1).', 0
flash_range:         db 'Check the address and block size.', 0
flash_request:       db 'Check the command on the host.', 0
flash_finish:        db 'Finish writing the BIOS first.', 0
