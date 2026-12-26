pc_null_interrupt:
    iret

pc_equipment:
    API_ENTER
    xor ax, ax
    mov ds, ax
    mov ax, [0410h]
    mov [ss:bp - 2], ax
    jmp api_return

; No printer port. Report a timeout, so that DOS does not lose the output.
pc_printer:
    mov ah, 1
    iret

pc_memory:
    API_ENTER
    xor ax, ax
    mov ds, ax
    mov ax, [0413h]
    mov [ss:bp - 2], ax
    jmp api_return

pc_time:
    API_ENTER
    cmp ah, 2
    je .rtc
    cmp ah, 4
    je .rtc
    xor bx, bx
    mov ds, bx
    cmp ah, 0
    je .read
    cmp ah, 1
    jne api_error
    cmp cx, 0018h
    ja api_error
    jb .set
    cmp dx, 00B0h
    jae api_error
.set:
    cli
    RUNTIME_ENTER
    mov byte [es:PC_CLOCK_SET], 1
    RUNTIME_LEAVE
    mov [046Ch], dx
    mov [046Eh], cx
    mov byte [0470h], 0
    jmp api_board_ok
.read:
    cli
    mov ax, [046Eh]
    mov [ss:bp - 6], ax
    mov ax, [046Ch]
    mov [ss:bp - 8], ax
    xor ax, ax
    xchg al, [0470h]
    mov [ss:bp - 2], ax
    jmp api_board_ok
.rtc:
    RUNTIME_ENTER
    call pc_read_clock
    jc .failed
    mov si, PC_SECTOR
    cmp byte [ss:bp - 1], 2
    je .reply
    add si, 4
.reply:
    mov ax, [es:si]                ; wire order CH, CL, DH, DL (packed BCD)
    xchg al, ah
    mov [ss:bp - 6], ax
    mov ax, [es:si+2]
    xchg al, ah
    mov [ss:bp - 8], ax
    mov byte [ss:bp - 1], 0
    RUNTIME_LEAVE
    jmp api_board_ok
.failed:
    RUNTIME_LEAVE
    jmp api_error

; DS=ROM, ES=bank. CF=error with AL=status, else PC_SECTOR holds a snapshot.
; Clobbers AX/BX/CX/DX/SI/DI. Never take the shared buffer from an interrupted
; disk transfer. DOS uses AH=04h for the date but AH=00h for the time of day.
pc_read_clock:
    xor al, al
    cmp byte [es:BIOS_STATE_BASE + DBG_TIMER], 0
    jne .unavailable
    cmp byte [es:BIOS_STATE_BASE + SMART_SESSION], SMART_DISPLAY
    jne .unavailable
    mov al, NET_CLOCK
    mov bx, NET_MARKER
    call sd_exchange
    jc .done
    cmp byte [es:PC_CLOCK_SET], 0
    jne .done                      ; CF clear, preserve a running or user-set clock
    push ds
    xor ax, ax
    mov ds, ax
    cli
    mov ax, [es:PC_SECTOR+8]
    mov [046Ch], ax
    mov ax, [es:PC_SECTOR+10]
    mov [046Eh], ax
    mov byte [0470h], 0
    mov byte [es:PC_CLOCK_SET], 1
    pop ds
    ret
.unavailable:
    stc
.done:
    ret

