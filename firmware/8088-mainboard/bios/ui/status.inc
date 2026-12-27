; Write-only 20x4 status panel. No navigation or input depends on these writes.
; DS=ROM, ES=monitor state. Diagnostics keep their own stable heading.
MENU_BAR_CELLS equ LCD_COLUMNS - 2
%if LCD_COLUMNS != MENU_FIELD
    %error Status fields must fit the LCD
%endif

; Cache the session shown on the overview. FFh means a diagnostic or
; boot status is on screen. Menu navigation then costs no LCD writes.
lcd_status_poll:
    cmp byte [es:MENU_DIRTY], 0
    jne .page
    cmp byte [es:LCD_SESSION], 0FFh
    jne .overview
    ret
.page:
    mov di, SCREEN_BUFFER
    mov al, [es:MENU_PAGE]
    cmp al, PAGE_IRQ_TEST
    je .irq
    cmp al, PAGE_IRQ_RESULT
    je .irq
    cmp al, PAGE_TEST
    je .memory
    cmp al, PAGE_RESULT
    je .memory
    cmp al, PAGE_CANCELLED
    je .memory
    cmp al, PAGE_SD_ERROR
    je .boot
    cmp al, PAGE_SD_BUSY
    je .boot
.overview:
    mov al, [es:SMART_SESSION]
    cmp al, [es:LCD_SESSION]
    jne .refresh
    ret
.refresh:
    mov [es:LCD_SESSION], al
    mov di, SCREEN_BUFFER
    mov si, ui_lcd_title
    call menu_line
    mov si, info_ram
    call info_line
    mov si, ui_lcd_wait
    cmp byte [es:SMART_SESSION], 0
    je .link
    mov si, ui_lcd_online
.link:
    call menu_line
    mov si, info_uart
    call menu_line
    jmp .queue
.irq:
    mov si, menu_irq_title
    call menu_line
    call menu_irq_render
    jmp .done
.boot:
    call boot_status_title
    call menu_line
    mov bl, 1
    call .row
    mov bl, 2
    call .row
    mov bl, 3
    call .row
    jmp .done
.row:
    mov al, [es:MENU_PAGE]
    jmp boot_status_line
.memory:
    mov si, memory_title
    call menu_line
    call menu_memory_progress
    mov al, [es:MENU_PAGE]
    cmp al, PAGE_TEST
    jne .result
    mov si, memory_region
    jmp short .block
.result:
    mov si, memory_stopped
    cmp al, PAGE_CANCELLED
    je .block
    mov si, memory_ok
    cmp byte [es:MEM_ERROR], 0
    je .block
    mov si, memory_failure
    mov ax, [es:MEM_FAIL_ADDR]
    mov dl, [es:MEM_FAIL_HI]
    jmp short .region
.block:
    mov ax, [es:MEM_BLOCK]
    mov dl, [es:MEM_BLOCK_HI]
.region:
    call menu_memory_region
    call menu_memory_counts
.done:
    mov byte [es:LCD_SESSION], 0FFh
.queue:
    mov byte [es:SCREEN_POSITION], 0
    mov byte [es:SCREEN_COMMAND], 0
    ret

ui_lcd_title: db '8088 BIOS ', BIOS_VERSION, 0
ui_lcd_online: db 'SMART IO CONNECTED',0
ui_lcd_wait: db 'WAITING FOR SMART IO',0

memory_region: db 'RAM: 00000-00000', 0
memory_ok: db 'DONE 00000-00000', 0
memory_failure: db 'FAIL 00000-00000', 0
memory_stopped: db 'STOP 00000-00000', 0
memory_counts: db 'OK:0000000 B:0000000', 0

menu_memory_counts:
    mov di, SCREEN_BUFFER + 60
    mov si, memory_counts
    call menu_line
    mov di, SCREEN_BUFFER + 63
    mov ax, [es:MEM_OK]
    mov dx, [es:MEM_OK + 2]
    call menu_decimal7
    mov di, SCREEN_BUFFER + 73
    mov ax, [es:MEM_BAD]
    mov dx, [es:MEM_BAD + 2]
    call menu_decimal7
    ret

; DL:AX=20-bit address, SI=region label. Show its inclusive 16-byte block.
menu_memory_region:
    push ax
    mov di, SCREEN_BUFFER + 40
    call menu_line
    mov di, SCREEN_BUFFER + 45
    pop ax
    and ax, 0FFF0h
    push ax
    call menu_hex20
    inc di                         ; leave the separating '-' intact
    pop ax
    add ax, 15
    call menu_hex20
    ret

; 160 units per pass (ten 64-KiB banks, 16 units per bank).
menu_memory_progress:
    xor ax, ax
    mov al, [es:MEM_PHASE]
    mov bx, 160
    mul bx
    mov bx, ax
    xor ax, ax
    mov al, [es:MEM_ADDR_HI]
    mov cl, 4
    shl ax, cl
    add bx, ax
    mov ax, [es:MEM_ADDR]
    mov cl, 12
    shr ax, cl
    add ax, bx
    mov bx, 1600
    jmp menu_bar

; AX=completed, BX=total, ES:DI=bar. MUL uses the full 32-bit product.
menu_bar:
    test bx, bx
    jz .empty
    mov cx, MENU_BAR_CELLS
    mul cx
    div bx
    jmp short menu_bar_cells
.empty:
    xor ax, ax
menu_bar_cells:
    mov bx, ax
    cmp bx, MENU_BAR_CELLS
    jbe .bounded
    mov bx, MENU_BAR_CELLS
.bounded:
    mov al, '['
    stosb
    mov cx, MENU_BAR_CELLS
.cell:
    mov al, ' '
    test bx, bx
    jz .space
    mov al, '#'
    dec bx
.space:
    stosb
    loop .cell
    mov al, ']'
    stosb
    ret

; Refresh one LCD operation per event-loop iteration, not a blocking screen.
; Startup/clear retain the conservative driver delays. Normal DDRAM writes
; use a shorter delay so UART FIFO is drained frequently during a RAM test.
lcd_status_step:
    push ax
    push bx
    push cx
    cmp byte [es:SCREEN_POSITION], 80
    jae .done
    mov al, [es:SCREEN_POSITION]
    xor ah, ah
    cmp byte [es:SCREEN_COMMAND], 0
    jne .data
    mov bl, LCD_COLUMNS
    div bl
    xor bx, bx
    mov bl, al
    mov al, [lcd_row_commands + bx]
    out LCD_COMMAND_PORT, al
    mov byte [es:SCREEN_COMMAND], 1
    jmp short .delay
.data:
    mov bx, ax
    mov al, [es:SCREEN_BUFFER + bx]
    out LCD_DATA_PORT, al
    inc byte [es:SCREEN_POSITION]
    mov al, [es:SCREEN_POSITION]
    xor ah, ah
    mov bl, LCD_COLUMNS
    div bl
    test ah, ah
    jnz .delay
    mov byte [es:SCREEN_COMMAND], 0
.delay:
    mov cx, 128
.wait:
    loop .wait
.done:
    pop cx
    pop bx
    pop ax
    ret

lcd_row_commands: db LCD_LINE1, LCD_LINE2, LCD_LINE3, LCD_LINE4

; DS=ROM. Each row is shorter than 20 cells so lcd_write_line consumes
; its terminator and leaves SI at the next row. Clobbers AX/BX/CX/SI.
pc_lcd_boot_error:
    mov si, .message
    xor bx, bx
.row:
    mov al, [lcd_row_commands + bx]
    call lcd_write_line
    inc bx
    cmp bl, BIOS_LCD_ROWS
    jb .row
    ret
.message: db 'BOOT FAILED',0,'Check disk image',0
          db 'To retry, press',0,'Ctrl+Alt+Del',0

; LCD remains a board status display while the OS owns the UART console.
pc_lcd_status:
    push ax
    push si
    mov al, LCD_LINE1
    mov si, pc_lcd_title
    call lcd_write_line
    mov al, LCD_LINE2
    mov si, pc_lcd_console
    cmp byte [es:VIDEO_ACTIVE], 0
    je .console
    call video_description
.console:
    call lcd_write_line
    RUNTIME_ENTER
    call pc_boot_source
    jc .unavailable
    cmp byte [es:PC_SD], 0
    je .uart_disk
    ; Keep the image name in ES:DX while printing the access mode.
    test dx, dx
    jnz .hard_disk
    mov dx, SD_DRIVES + 1
    mov si, pc_lcd_sd
    cmp byte [es:SD_DRIVES], SD_RW
    jne .disk
    mov si, pc_lcd_sd_writable
    jmp short .disk
.hard_disk:
    mov dx, HD_MODE + 1
    mov si, pc_lcd_hd
    cmp byte [es:HD_MODE], SD_RW
    jne .disk
    mov si, pc_lcd_hd_writable
    jmp short .disk
.unavailable:
    mov si, sd_image
    mov al, [es:SD_DRIVES]
    or al, [es:HD_MODE]
    jnz .disk
    mov si, sd_no_disk
    jmp short .disk
.uart_disk:
    mov si, pc_lcd_disk_readonly
    cmp byte [es:PC_WRITABLE], 1
    jne .disk
    mov si, pc_lcd_disk_writable
.disk:
    mov al, LCD_LINE3
    call lcd_write_line
    mov al, LCD_LINE4
    push ds
    mov si, pc_lcd_blank
    test dx, dx
    jz .filename
    mov si, dx
    push es
    pop ds
.filename:
    call lcd_write_line
    pop ds
    RUNTIME_LEAVE
    pop si
    pop ax
    ret
pc_lcd_title: db 'OPERATING SYSTEM', 0
pc_lcd_console: db 'UART CONSOLE 80X25', 0
pc_lcd_sd: db 'MICROSD A: READ ONLY', 0
pc_lcd_sd_writable: db 'MICROSD A: READ/WR', 0
pc_lcd_hd: db 'MICROSD C: READ ONLY', 0
pc_lcd_hd_writable: db 'MICROSD C: READ/WR', 0
pc_lcd_disk_readonly: db 'DISK A: READ ONLY', 0
pc_lcd_disk_writable: db 'DISK A: READ/WRITE', 0
pc_lcd_blank: db 0
