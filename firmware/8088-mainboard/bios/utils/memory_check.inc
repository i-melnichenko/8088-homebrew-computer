; Test POST-approved banks in 00000h..9FFFFh. Payload RAM is destructive;
; the working bank below offset 8800h and its FC00h..FFFFh stack are restored.
; Ten phases: write/verify 00, FF, 55, AA, and an address-dependent byte in
; payload RAM; probe reserved bytes during the five verify phases.
; Work is sliced into 16-byte units so menu/protocol remain responsive.
; Count every byte verification (five per address), continue after failures,
; and retain the first mismatch for the log. Counters are 32-bit.
memory_start:
    xor ax, ax
    mov [es:RAM_TEST_REMOTE], al
    mov byte [es:RAM_TEST_STATE], 1
    mov [es:RAM_TEST_UNITS], ax
    mov [es:RAM_TEST_UNITS + 2], ax
    mov [es:MEM_ADDR], ax
    mov [es:MEM_ADDR_HI], al
    mov [es:MEM_BLOCK], ax
    mov [es:MEM_BLOCK_HI], al
    mov [es:MEM_FAIL_HI], al
    mov [es:MEM_FAIL_ADDR], ax
    mov [es:MEM_EXPECTED], al
    mov [es:MEM_ACTUAL], al
    mov [es:MEM_PHASE], al
    mov [es:MEM_ERROR], al
    mov [es:MEM_OK], ax
    mov [es:MEM_OK + 2], ax
    mov [es:MEM_BAD], ax
    mov [es:MEM_BAD + 2], ax
    mov [es:MEM_BAD_CELLS], ax
    mov [es:MEM_BAD_CELLS + 2], ax
    mov [es:MEM_BAD_CELLS + 4], al
    mov byte [es:MENU_PAGE], PAGE_TEST
    ret

; Idempotent cancellation. Retain progress, counters and the first failure.
memory_cancel:
    cmp byte [es:RAM_TEST_STATE], 1
    jne .done
    mov byte [es:RAM_TEST_STATE], 3
    mov byte [es:RAM_TEST_REMOTE], 0
    mov byte [es:MENU_PAGE], PAGE_CANCELLED
    mov byte [es:MENU_DIRTY], 1
.done:
    ret

memory_step:
    cmp byte [es:MENU_PAGE], PAGE_TEST
    je .active
    ret
.active:
    cmp byte [es:RAM_TEST_REMOTE], 0
    je .heartbeat_ok
    test byte [ss:RT_FLAGS], RT_TIMER
    jz .software_heartbeat
    mov ax, [ss:RT_TICKS]
    sub ax, [ss:RT_HEARTBEAT_LAST]
    cmp ax, 37                     ; two seconds without STATUS/START retry
    jb .heartbeat_ok
    jmp .heartbeat_expired
.software_heartbeat:
    sub word [es:RAM_TEST_HEARTBEAT], 1
    jnz .heartbeat_ok
 .heartbeat_expired:
    call memory_cancel
    ret
.heartbeat_ok:
    push es
    push si
    push bp
    mov bx, [es:MEM_ADDR]
    mov [es:MEM_BLOCK], bx
    mov al, [es:MEM_ADDR_HI]
    mov [es:MEM_BLOCK_HI], al
    mov dl, [es:MEM_PHASE]
    mov si, dx
    and si, 7
    shr si, 1
    xor ax, ax
    mov al, [es:MEM_ADDR_HI]
    mov cl, 12
    shl ax, cl
    mov es, ax
    mov bp, ax                      ; segment zero contains live BIOS data
    mov cx, 16
.byte:
    cmp dl, 8
    jae .address
    mov al, [memory_patterns + si]
    jmp short .value
.address:
    mov ax, bx
    xor al, ah
    xor al, [ss:BIOS_STATE_BASE + MEM_ADDR_HI]
.value:
    test bp, bp
    jnz .direct
    cmp bx, FLASHER_BASE
    jb .reserved
    cmp bx, SRAM_STACK_BOTTOM
    jae .reserved
.direct:
    test dl, 1
    jnz .verify
    mov [es:bx], al
    jmp short .next
.reserved:
    ; No stack access or state update while a live SRAM byte is overwritten.
    ; Even phases only advance; odd phases perform the five probes.
    test dl, 1
    jz .next
    pushf
    cli
    mov dh, [es:bx]
    mov [es:bx], al
    mov ah, [es:bx]
    mov [es:bx], dh
    popf
    jmp short .compare
.verify:
    mov ah, [es:bx]
.compare:
    cmp al, ah
    jne .failed
    add word [ss:BIOS_STATE_BASE + MEM_OK], 1
    adc word [ss:BIOS_STATE_BASE + MEM_OK + 2], 0
.next:
    inc bx
    loop .byte
    pop bp
    pop si
    pop es
    add word [es:RAM_TEST_UNITS], 1
    adc word [es:RAM_TEST_UNITS + 2], 0
    mov [es:MEM_ADDR], bx
    test bx, bx
    je .bank
    test bx, 07FFh
    jnz .done
    mov byte [es:MENU_DIRTY], 1
.done:
    ret
.bank:
    inc byte [es:MEM_ADDR_HI]
    mov al, [es:RAM_BLOCKS]
    cmp [es:MEM_ADDR_HI], al
    jne .redraw
.phase:
    mov byte [es:MEM_ADDR_HI], 0
    inc byte [es:MEM_PHASE]
    cmp byte [es:MEM_PHASE], 10
    jb .redraw
    mov byte [es:MENU_PAGE], PAGE_RESULT
    mov byte [es:RAM_TEST_STATE], 2
    mov byte [es:RAM_TEST_REMOTE], 0
.redraw:
    mov byte [es:MENU_DIRTY], 1
    ret
.failed:
    add word [ss:BIOS_STATE_BASE + MEM_BAD], 1
    adc word [ss:BIOS_STATE_BASE + MEM_BAD + 2], 0
    ; Keep every failed tile marked across all later passes. ES still
    ; addresses the tested segment, SS addresses the protected state.
    push ax
    push bx
    push cx
    mov ah, [ss:BIOS_STATE_BASE + MEM_ADDR_HI]
    mov al, bh
    mov cl, 6
    shr ax, cl                      ; 20-bit address >> 14
    mov bx, ax
    and al, 7
    mov cl, 3
    shr bx, cl
    mov cl, al
    mov al, 1
    shl al, cl
    or [ss:BIOS_STATE_BASE + MEM_BAD_CELLS + bx], al
    pop cx
    pop bx
    pop ax
    cmp byte [ss:BIOS_STATE_BASE + MEM_ERROR], 0
    jne .next
    mov [ss:BIOS_STATE_BASE + MEM_FAIL_ADDR], bx
    mov [ss:BIOS_STATE_BASE + MEM_EXPECTED], al
    mov al, [ss:BIOS_STATE_BASE + MEM_ADDR_HI]
    mov [ss:BIOS_STATE_BASE + MEM_FAIL_HI], al
    mov [ss:BIOS_STATE_BASE + MEM_ACTUAL], ah
    mov byte [ss:BIOS_STATE_BASE + MEM_ERROR], 1
    mov byte [ss:BIOS_STATE_BASE + MENU_DIRTY], 1
    jmp .next

memory_patterns: db 00h, 0FFh, 055h, 0AAh
