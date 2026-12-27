; Dynamic values use the same POST state and runtime flags as UART INFO.
info_line:
    cmp si, info_ram
    je .ram
    cmp si, info_banks
    je .banks
    cmp si, info_pic_missing
    je .pic
    cmp si, info_pit_missing
    je .pit
    cmp si, info_timer_software
    je .timer
    cmp si, info_uart_polling
    je .uart
    cmp si, info_smart_polling
    je .smart
    jmp menu_line
.pic:
    cmp byte [es:PIC_PRESENT], 1
    jne .line
    mov si, info_pic_masked
    cmp byte [ss:RT_FLAGS], 0
    je .line
    mov si, info_pic_active
    jmp .line
.pit:
    cmp byte [es:PIT_PRESENT], 1
    jne .line
    mov si, info_pit_stopped
    cmp byte [es:PIT_RUNNING], 1
    jne .line
    mov si, info_pit_running
    jmp .line
.timer:
    test byte [ss:RT_FLAGS], RT_TIMER
    jz .line
    mov si, info_timer_irq
    jmp .line
.uart:
    test byte [ss:RT_FLAGS], RT_UART
    jz .line
    mov si, info_uart_irq
    jmp .line
.smart:
    cmp byte [es:SMART_IRQ], SMART_IRQ_ON
    jne .line
    mov si, info_smart_irq1
    cmp byte [es:SMART_LINE], SMART_IRQ1
    je .line
    mov si, info_smart_irq5
    cmp byte [es:SMART_LINE], SMART_IRQ6
    jne .line
    mov si, info_smart_irq6
.line:
    jmp menu_line
.banks:
    push dx
    push di
    call menu_line
    pop bx
    push di
    mov di, bx
    add di, 7
    call ram_bank_count
    mov cx, ax
    mov al, '0'
.bank:
    stosb
    dec cx
    jz .done
    mov byte [es:di], ','
    inc di
    inc al
    jmp short .bank
.done:
    pop di
    pop dx
    ret
.ram:
    push dx
    push di
    call menu_line
    mov ax, [ss:0413h]
    pop bx
    add bx, 7                       ; last of three digits after "RAM: "
    mov si, 10
    mov cx, 3
.decimal:
    xor dx, dx
    div si
    add dl, '0'
    mov [es:bx], dl
    dec bx
    loop .decimal
    pop dx
    ret

; Fields in the order of the monitor pane. Zero leaves a gap between groups.
; The label ends at the first colon. UART INFO has its own record below.
info_items:
    dw info_bios, info_board, info_cpu, info_rom, info_rom_address, info_api_version, 0
    dw info_ram, info_banks, info_work_bank, 0
    dw info_pic_missing, info_pit_missing, info_timer_software, info_int_available, 0
    dw info_uart, info_uart_address, info_uart_polling, info_wire_version, info_smart_polling
info_items_end:
INFO_ITEM_COUNT equ (info_items_end - info_items) / 2
; Keep all Info fields above the shortcut row.
%if UI_FIRST_ROW + INFO_ITEM_COUNT > UI_BOTTOM
    %error TFT Info pane overflows the menu
%endif

info_bios: db 'BIOS: ', BIOS_VERSION, 0
info_board: db 'Board: Rev 2', 0
info_cpu: db 'CPU: 8088', 0
info_ram: db 'RAM: --- KiB', 0
info_rom: db 'ROM: 32 KiB', 0
info_uart: db 'UART: 9600 8N1', 0
info_wire_version: db 'Protocol: ', PROTO_VERSION_TEXT, 0
info_api_version: db 'API: ', '0' + BIOS_API_VERSION, 0
info_rom_address: db 'ROM at: F800:0000', 0
info_uart_address: db 'UART I/O: 3F8-3FF', 0
info_banks: db 'Banks: ', 0
info_work_bank: db 'Work bank: 0', 0
info_int_available: db 'Soft INT: Available', 0
info_pic_missing: db 'PIC: Not detected', 0
info_pic_masked: db 'PIC: Masked', 0
info_pic_active: db 'PIC: IRQ on', 0
info_pit_missing: db 'PIT: Not detected', 0
info_pit_stopped: db 'PIT: Stopped', 0
info_pit_running: db 'PIT: Running', 0
info_timer_software: db 'Timer: Software', 0
info_timer_irq: db 'Timer: IRQ0 18.2 Hz', 0
info_uart_polling: db 'UART RX: Polling', 0
info_uart_irq: db 'UART RX: IRQ4', 0
info_smart_polling: db 'Keyboard: Polling', 0
info_smart_irq1: db 'Keyboard: IRQ1', 0
info_smart_irq5: db 'Keyboard: IRQ5', 0
info_smart_irq6: db 'Keyboard: IRQ6', 0
info_protocol: db 'BIOS ', BIOS_VERSION, ';rev2;ROM F8000;SRAM '
info_protocol_ram: db '640K;UART 3F8 9600 8N1;protocol ', PROTO_VERSION_TEXT, ';API 1;RAM mask '
info_protocol_mask: db '1F;work 0;INT 1;PIC '
info_protocol_pic: db '0;PIT '
info_protocol_pit: db '0;CLK '
info_protocol_clock: db '0;IRQ '
info_protocol_irq: db '0'
info_protocol_end:

%if info_protocol_end - info_protocol + 1 > PROTO_MAX_PAYLOAD
    %error INFO reply exceeds protocol payload limit
%endif
%if info_protocol_end - info_protocol + 8 > MONITOR_MAX_PACKET
    %error INFO reply exceeds the UART packet buffer
%endif
