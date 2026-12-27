; ROM monitor. Drivers and memory constants are included by bios/main.asm.
; Packet buffers and upload state remain in RAM_SEGMENT:0000..01FF.
monitor_ready:
    LOAD_STATE ax
    mov es, ax
    xor ax, ax
    xor di, di
    mov cx, 256
    rep stosw
    RUNTIME_ENTER
    call net_wipe
    RUNTIME_LEAVE
    mov byte [es:IRQ_TEST_VALID], 0
    mov ax, bp
    mov [es:RAM_BANK_MASK], al
    mov byte [es:RAM_TEST_STATE], 0
    mov byte [es:RAM_TEST_START_VALID], 0
    mov byte [es:RAM_TEST_REMOTE], 0
    mov word [es:RAM_TEST_HEARTBEAT], 0
    mov word [es:RAM_TEST_UNITS], 0
    mov word [es:RAM_TEST_UNITS + 2], 0
    mov byte [es:MEM_ADDR_HI], 0
    mov byte [es:MEM_BLOCK_HI], 0
    mov byte [es:MEM_FAIL_HI], 0
    ; BDA conventional size covers contiguous banks starting at physical zero.
    mov dx, bp
    xor ax, ax
.contiguous:
    shr dx, 1
    jnc .size
    add ax, 128
    jmp .contiguous
.size:
    mov [ss:0413h], ax
    mov cl, 6
    shr ax, cl
    mov [es:RAM_BLOCKS], al
    mov byte [es:MENU_PAGE], PAGE_POST
    mov byte [es:MENU_DIRTY], 1
    mov byte [es:LCD_SESSION], 0FFh
    mov byte [es:SMART_REQUEST], SMART_KEYS
    call video_monitor_init
    call video_text_bda
    ; Finish the stackless RAM probe before using the video driver. A
    ; late display will receive the same log from the saved test results.
    call post_video_start
    mov al, POST_RAM_TOTAL
    call post_through
    call pic_detect
    mov al, POST_PIC
    call post_through
    call pit_detect
    mov al, POST_COUNTER
    call post_through
    call runtime_initialize
    call post_check_results
    mov si, greeting
    call uart_print

; Foreground protocol/menu work; optional IRQs collect time and UART bytes.
monitor_loop:
    call monitor_read_frame
    jc .idle
    call monitor_dispatch
.idle:
    call boot_step
    test al, al
    jnz pc_boot
    call smart_keyboard_monitor
    call video_monitor_poll
    call keyboard_menu_step
    test al, al
    jnz pc_boot
    call memory_step
    call lcd_status_poll
    call menu_render
    call lcd_status_step
    call ui_step
    call menu_irq_step
    jmp monitor_loop
