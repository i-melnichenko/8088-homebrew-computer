; UART INFO reply; the summary string is defined with the monitor Info data.
monitor_info:
    cmp word [es:DECODE_BUFFER + 3], 0
    jne .bad
    mov byte [es:RX_BUFFER + 5], 0
    mov si, info_protocol
    mov di, RX_BUFFER + 6
    mov cx, info_protocol_end - info_protocol
    rep movsb
    ; Monitor capacity before OS relocation.
    mov ax, [ss:0413h]
    mov bx, 10
    mov di, RX_BUFFER + 6 + info_protocol_ram - info_protocol + 2
    mov cx, 3
.decimal:
    xor dx, dx
    div bx
    add dl, '0'
    mov [es:di], dl
    dec di
    loop .decimal
    mov al, [es:RAM_BANK_MASK]
    mov di, RX_BUFFER + 6 + info_protocol_mask - info_protocol
    call menu_hex8
    mov al, [es:PIC_PRESENT]
    add al, '0'
    mov [es:RX_BUFFER + 6 + info_protocol_pic - info_protocol], al
    mov al, [es:PIT_PRESENT]
    add al, '0'
    mov [es:RX_BUFFER + 6 + info_protocol_pit - info_protocol], al
    mov al, [es:PIT_RUNNING]
    add al, '0'
    mov [es:RX_BUFFER + 6 + info_protocol_clock - info_protocol], al
    mov al, [ss:RT_FLAGS]
    add al, '0'
    mov [es:RX_BUFFER + 6 + info_protocol_irq - info_protocol], al
    mov cx, info_protocol_end - info_protocol + 1
    jmp monitor_reply_data
.bad:
    mov al, 5
    jmp monitor_reply
