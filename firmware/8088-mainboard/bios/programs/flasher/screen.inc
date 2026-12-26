; Status shared by the independent video page and the optional 20x4 LCD.
; Reuse the BIOS framebuffer, with one private redraw flag after flasher state.
FLASHER_SCREEN_RESCAN equ EEPROM_STATE_END
FLASHER_LCD_COMMAND_PORT equ 080h
FLASHER_LCD_DATA_PORT equ 081h
%if FLASHER_SCREEN_RESCAN >= STATE_END_OFFSET
    %error Flasher screen state exceeds the reserved state page
%endif

; BX=status descriptor. DX=1 uses validated EEPROM-relative SI/CX range;
; DX=0 shows the complete EEPROM window. Preserve the command's registers.
eeprom_screen_update:
    pushf
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push bp
    ; Keep the failed write and its block visible through inspection reads
    ; and rejected resets until the host successfully retries the write.
    cmp byte [eeprom_last_status], 19
    jne .status
    mov bx, eeprom_screen_write_failed
    mov si, [eeprom_last_address]
    mov cx, [eeprom_last_length]
    mov dx, 1
.status:
    cmp bx, eeprom_screen_read_ok
    je .read
    cmp bx, eeprom_screen_write_ok
    je .write
    cmp bx, eeprom_screen_write_failed
    jne .queue
.write:
    mov word [eeprom_read_next], 0    ; a write invalidates previous reads
    cmp word [eeprom_next], 8000h
    jne .queue
    mov bx, eeprom_screen_written
    jmp short .queue
.read:
    ; Count only the contiguous prefix read from F8000h. A duplicate
    ; cannot advance the bar, nor can a random read of the final byte.
    test si, si
    jnz .extend
    cmp word [eeprom_read_next], 8000h
    jne .extend
    mov word [eeprom_read_next], 0
.extend:
    cmp si, [eeprom_read_next]
    ja .queue
    mov ax, si
    add ax, cx
    cmp ax, [eeprom_read_next]
    jbe .check_read
    mov [eeprom_read_next], ax
.check_read:
    cmp word [eeprom_read_next], 8000h
    jne .queue
    mov bx, eeprom_screen_read_done
    cmp byte [eeprom_started], 0
    je .queue
    cmp word [eeprom_next], 8000h
    je .queue
    mov bx, eeprom_screen_incomplete
.queue:
    mov [eeprom_status], bx
    mov byte [eeprom_dirty], 1
    test dx, dx
    jz .window
    mov [eeprom_first], si
    mov ax, si
    add ax, cx
    dec ax
    mov [eeprom_last], ax
    jmp short .range
.window:
    xor si, si
    mov cx, 8000h
.range:
    mov bp, si
    add cx, si
    dec cx
    mov dx, cx
    mov di, SCREEN_BUFFER
    mov si, eeprom_screen_title
    call eeprom_screen_line
    lea si, [bx+STATUS_LCD]
    call eeprom_screen_line
    mov si, eeprom_screen_range
    call eeprom_screen_line
    mov si, eeprom_screen_footer
    cmp byte [eeprom_started], 0
    je .footer
    cmp word [eeprom_next], 8000h
    je .footer
    mov si, eeprom_screen_power
.footer:
    call eeprom_screen_line
    mov di, SCREEN_BUFFER + 46
    mov ax, bp
    add ax, 8000h
    call eeprom_screen_hex16
    mov di, SCREEN_BUFFER + 52
    mov ax, dx
    add ax, 8000h
    call eeprom_screen_hex16
    mov byte [es:MENU_DIRTY], 1
    cmp byte [es:SCREEN_POSITION], 80
    jb .rescan
    mov byte [es:SCREEN_POSITION], 0
    mov byte [es:SCREEN_COMMAND], 0
    mov byte [es:FLASHER_SCREEN_RESCAN], 0
    jmp .done
.rescan:
    ; Finish this pass even during continuous host traffic. A second pass
    ; then updates cells already written before the latest status arrived.
    mov byte [es:FLASHER_SCREEN_RESCAN], 1
.done:
    pop bp
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    popf
    ret

eeprom_screen_line:
    mov cx, 20
.copy:
    lodsb
    test al, al
    jz .pad
    stosb
    loop .copy
    ret
.pad:
    mov al, ' '
    rep stosb
    ret

eeprom_screen_hex16:
    mov cx, 4
.digit:
    rol ax, 1
    rol ax, 1
    rol ax, 1
    rol ax, 1
    push ax
    and al, 0Fh
    add al, '0'
    cmp al, '9'
    jbe .write
    add al, 'A' - '9' - 1
.write:
    stosb
    pop ax
    loop .digit
    ret

; One short LCD operation per polling iteration, matching the BIOS renderer.
; Entry preserves LCD configuration and UART FIFOs; no clear/startup delay.
eeprom_lcd_step:
    cmp byte [es:MENU_DIRTY], 0
    je .done
    push ax
    push bx
    push cx
    cmp byte [es:SCREEN_POSITION], 80
    jb .cell
    cmp byte [es:FLASHER_SCREEN_RESCAN], 0
    jne .rescan
    mov byte [es:MENU_DIRTY], 0
    jmp .restore
.rescan:
    mov byte [es:FLASHER_SCREEN_RESCAN], 0
    mov byte [es:SCREEN_POSITION], 0
    mov byte [es:SCREEN_COMMAND], 0
.cell:
    xor ax, ax
    mov al, [es:SCREEN_POSITION]
    cmp byte [es:SCREEN_COMMAND], 0
    jne .data
    mov bl, 20
    div bl
    xor bx, bx
    mov bl, al
    mov al, [eeprom_screen_rows + bx]
    out FLASHER_LCD_COMMAND_PORT, al
    mov byte [es:SCREEN_COMMAND], 1
    jmp .delay
.data:
    mov bx, ax
    mov al, [es:SCREEN_BUFFER + bx]
    out FLASHER_LCD_DATA_PORT, al
    inc byte [es:SCREEN_POSITION]
    mov al, [es:SCREEN_POSITION]
    xor ah, ah
    mov bl, 20
    div bl
    test ah, ah
    jnz .delay
    mov byte [es:SCREEN_COMMAND], 0
.delay:
    mov cx, 128
.wait:
    loop .wait
.restore:
    pop cx
    pop bx
    pop ax
.done:
    ret

eeprom_screen_rows: db 080h, 0C0h, 094h, 0D4h
eeprom_screen_title: db 'BIOS FLASHER', 0
eeprom_screen_range: db 'ROM: F0000-F0000', 0
eeprom_screen_footer: db 'HOST RESET TO EXIT', 0
eeprom_screen_power: db 'KEEP POWER ON', 0

; Last event, sampled only at frame boundaries. Variables live in the
; ORG-0 image so a new handoff always starts with a clean snapshot.
eeprom_status:    dw 0
eeprom_first:     dw 0FFFFh          ; no validated block yet
eeprom_last:      dw 0
eeprom_read_next: dw 0
eeprom_dirty:     db 0

; Video badge, status and hint pointers, followed by the LCD status.
STATUS_BADGE equ 0
STATUS_TEXT  equ 2
STATUS_HINT  equ 4
STATUS_LCD   equ 6

eeprom_screen_ready:
    dw ui_badge_ready, flash_waiting, flash_start
    db 'READY', 0
eeprom_screen_read_ok:
    dw ui_badge_busy, flash_reading, flash_serial
    db 'READ OK', 0
eeprom_screen_read_done:
    dw ui_badge_done, flash_read_done, flash_check
    db 'READ OK', 0
eeprom_screen_incomplete:
    dw ui_badge_error, flash_incomplete, flash_finish
    db 'WRITE INCOMPLETE', 0
eeprom_screen_write_ok:
    dw ui_badge_busy, flash_writing, flash_serial
    db 'WRITE OK', 0
eeprom_screen_written:
    dw ui_badge_ready, flash_written, flash_verify
    db 'WRITE OK', 0
eeprom_screen_write_failed:
    dw ui_badge_error, flash_failed, flash_switch
    db 'WRITE FAILED', 0
eeprom_screen_bad_read:
    dw ui_badge_error, flash_bad_read, flash_range
    db 'INVALID READ', 0
eeprom_screen_bad_write:
    dw ui_badge_error, flash_bad_write, flash_range
    db 'INVALID WRITE', 0
eeprom_screen_bad_request:
    dw ui_badge_error, flash_bad_request, flash_request
    db 'INVALID REQUEST', 0
eeprom_screen_blocked:
    dw ui_badge_error, flash_blocked, flash_request
    db 'COMMAND UNAVAILABLE', 0
eeprom_screen_reset_blocked:
    dw ui_badge_error, flash_reset_blocked, flash_finish
    db 'RESET BLOCKED', 0
