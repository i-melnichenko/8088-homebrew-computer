; Monitor diagnostics. DS=ROM, ES=monitor state. ui_compose supplies AL=page,
; BL=row, DI=UI_LINE (blank), and handles the title and keyboard strip.
; Fields are two rows apart. A caption has two blank rows above, one below.

UI_BAR_WIDTH  equ UI_BODY_WIDTH - 5    ; one space and a right-aligned 100%

; Progress updates every 128 slices. 128 KiB / 16 * 10 / 128 = 640 per bank.
ui_ram_schedule:
    call ram_bank_count
    mov bx, 640
    mul bx
    mov bx, ax
    mov ax, [es:RAM_TEST_UNITS]
    mov dx, [es:RAM_TEST_UNITS+2]
    mov cx, 128
    div cx
    mov cx, 100
    mul cx
    div bx
    mov ah, [es:MEM_PHASE]
    cmp ah, 10                       ; the completed test retains pass 10
    jb .phase
    dec ah
.phase:
    cmp ax, [es:UI_RAM_PERCENT]       ; percent and phase are consecutive
    je .same
    mov [es:UI_RAM_PERCENT], ax
    or byte [es:UI_ROWS+1], 00001010b ; 9, 11: progress and pass
    jmp short .counts                ; include the final block of the previous pass
.same:
    test ah, 1
    jz .block                        ; write-only slices leave both counters alone
.counts:
    or byte [es:UI_ROWS+2], 1 << 2    ; 18: successful byte checks
    mov al, [es:MEM_ERROR]
    test al, al
    jz .block
    or byte [es:UI_ROWS+2], 1 << 4    ; 20: errors
    cmp al, [es:UI_RAM_ERROR]
    je .block
    mov [es:UI_RAM_ERROR], al
    or byte [es:UI_ROWS+2], 1 << 6    ; 22: first mismatch
.block:
    or byte [es:UI_ROWS+1], 1 << 5    ; 13: current bank and address
    ret

ui_memory:
    cmp bl, 2
    je .capacity
    cmp bl, 4
    je .banks
    mov si, ui_results
    ; A completed test has no active pass or current block.
    cmp al, PAGE_RESULT
    jne .active
    cmp bl, 7
    je ui_caption
    cmp bl, 9
    je .passed
    cmp bl, 11
    je .errors
    cmp byte [es:UI_RAM_ERROR], 0
    je .skip
    mov si, ui_first_error
    cmp bl, 14
    je ui_caption
    cmp bl, 16
    je .address
    cmp bl, 18
    je .expected
    cmp bl, 20
    je .got
.skip:
    ret
.active:
    cmp bl, 16
    je ui_caption
    mov si, ui_progress
    cmp bl, 7
    je ui_caption
    cmp bl, 9
    je .bar
    cmp bl, 11
    je .pass
    cmp bl, 13
    je .block
    cmp bl, 18
    je .passed
    cmp bl, 20
    je .errors
    cmp bl, 22
    jne .skip
    cmp byte [es:UI_RAM_ERROR], 0
    je .skip
    jmp .mismatch

; Reuse the installed RAM and bank list from Info, without the labels.
.capacity:
    mov si, info_ram
    call info_line
    mov dx, ui_installed
    mov si, UI_LINE + 4              ; past "RAM:"
    jmp short .align
.banks:
    mov si, info_banks
    call info_line
    mov dx, ui_banks
    mov si, UI_LINE + 6              ; past "Banks:"
.align:
    mov bx, UI_LINE + MENU_FIELD
    mov di, UI_LINE + UI_BODY_WIDTH
    call ui_right_field
    push di
    mov di, UI_LINE
    mov si, dx
    call menu_line
    pop di
    mov al, UI_VALUE
    jmp ui_value
.bar:
    mov al, [es:UI_RAM_PERCENT]
    mov cl, UI_BAR_WIDTH
    mul cl
    mov cl, 100
    div cl
    mov cl, al
    xor ch, ch
    mov bx, cx
    mov al, 0DBh                     ; CP437 solid block and light shade
    rep stosb
    mov cx, UI_BAR_WIDTH
    sub cx, bx
    mov al, 0B0h
    rep stosb
    mov byte [es:UI_LINE + UI_BODY_WIDTH - 1], '%'
    mov di, UI_LINE + UI_BODY_WIDTH - 2
    mov al, [es:UI_RAM_PERCENT]
    call ui_decimal
    mov al, UI_VALUE
    jmp ui_body
.pass:
    mov si, ui_pass
    xor bx, bx
    mov bl, [es:UI_RAM_PHASE]
    shl bx, 1
    mov bx, [ui_patterns+bx]
    mov al, UI_VALUE
    call ui_pair
    mov di, UI_LINE + 6
    mov al, [es:UI_RAM_PHASE]
    inc al
    call ui_decimal
    mov al, UI_TEXT
    mov dl, 1
    ret
.block:
    mov si, ui_bank
    call ui_copy
    mov dl, [es:MEM_BLOCK_HI]
    mov al, dl
    shr al, 1
    add al, '0'
    mov [es:UI_LINE + 5], al
    mov di, UI_LINE + UI_BODY_WIDTH - 13
    mov ax, [es:MEM_BLOCK]
    call menu_hex20
    inc di
    mov byte [es:di], '-'
    add di, 2
    mov ax, [es:MEM_BLOCK]
    add ax, 15
    call menu_hex20
    mov di, UI_LINE + UI_BODY_WIDTH - 13
    mov al, UI_VALUE
    jmp ui_value
.passed:
    mov si, ui_passed
    mov bx, MEM_OK
    mov ah, UI_VALUE
    jmp short .count
.errors:
    mov si, ui_errors
    mov bx, MEM_BAD
    mov ah, UI_VALUE
    cmp byte [es:UI_RAM_ERROR], 0
    je .count
    mov ah, UI_ERROR
.count:
    ; Make room for two group separators by expanding the digits backwards.
    call menu_line
    mov di, UI_LINE + UI_BODY_WIDTH - 9
    push ax
    mov ax, [es:bx]
    mov dx, [es:bx+2]
    call menu_decimal7
    lea bx, [di-1]
    pop ax
    mov di, UI_LINE + UI_BODY_WIDTH - 1
    mov cx, 7
.digit:
    mov al, [es:bx]
    mov [es:di], al
    dec di
    dec bx
    cmp cl, 5
    je .comma
    cmp cl, 2
    jne .next
.comma:
    mov byte [es:di], ','
    dec di
.next:
    loop .digit
.zero:
    inc di
    cmp di, UI_LINE + UI_BODY_WIDTH - 1
    je .number
    cmp byte [es:di], '0'
    je .pad
    cmp byte [es:di], ','
    jne .number
.pad:
    mov byte [es:di], ' '
    jmp short .zero
.number:
    mov al, ah
    jmp ui_value
.address:
    mov si, ui_address
    call ui_copy
    mov di, UI_LINE + UI_BODY_WIDTH - 5
    push di
    call .fail_address
    mov ah, UI_VALUE
    jmp short .hex
.expected:
    mov si, ui_expected
    mov al, [es:MEM_EXPECTED]
    mov ah, UI_VALUE
    jmp short .byte
.got:
    mov si, ui_got
    mov al, [es:MEM_ACTUAL]
    mov ah, UI_ERROR
.byte:
    push ax
    call ui_copy
    pop ax
    mov di, UI_LINE + UI_BODY_WIDTH - 2
    push di
    call menu_hex8
.hex:
    pop di
    mov al, ah
    jmp ui_value
; While the test runs the first mismatch takes one line below the counters.
.mismatch:
    mov si, ui_first
    mov bx, ui_mismatch
    mov al, UI_ERROR
    call ui_pair
    mov di, UI_LINE + UI_BODY_WIDTH - 21
    call .fail_address
    mov di, UI_LINE + UI_BODY_WIDTH - 10
    mov al, [es:MEM_ACTUAL]
    call menu_hex8
    mov di, UI_LINE + UI_BODY_WIDTH - 2
    mov al, [es:MEM_EXPECTED]
    call menu_hex8
    mov al, UI_TEXT
    mov dl, 1
    ret
.fail_address:
    mov dl, [es:MEM_FAIL_HI]
    mov ax, [es:MEM_FAIL_ADDR]
    jmp menu_hex20

; Only display a count for a test that actually ran. The hardware rows
; identify missing prerequisites. No display traffic during the IRQ wait loop.
ui_irq:
    cmp bl, 2
    je .route
    cmp bl, 4
    je .timer
    cmp bl, 6
    je .delivery
    mov si, ui_hardware
    cmp bl, 9
    je ui_caption
    cmp bl, 11
    je .ram0
    cmp bl, 13
    je .pit
    cmp bl, 15
    je .pic
    ret
.route:
    mov si, ui_route
    mov bx, ui_signal
    mov al, UI_VALUE
    jmp ui_pair
.timer:
    mov si, ui_timer
    mov bx, ui_frequency
    mov al, UI_VALUE
    jmp ui_pair
.ram0:
    mov si, ui_vectors
    mov bx, ui_available
    jmp short .good
.pit:
    mov si, ui_pit
    cmp byte [es:PIT_PRESENT], 1
    jne .missing
    mov bx, ui_stopped
    cmp byte [es:PIT_RUNNING], 1
    jne .bad
    mov bx, ui_running
    jmp short .good
.pic:
    mov si, ui_pic
    cmp byte [es:PIC_PRESENT], 1
    jne .missing
    mov bx, ui_detected
.good:
    mov al, UI_VALUE
    jmp ui_pair
.missing:
    mov bx, ui_missing
.bad:
    mov al, UI_ERROR
    jmp ui_pair
.delivery:
    mov si, ui_received
    mov bx, ui_waiting
    cmp al, PAGE_IRQ_TEST
    mov al, UI_VALUE
    je ui_pair
    mov ah, [es:IRQ_TEST_RESULT]
    mov bx, ui_irq_target
    test ah, ah
    jz .received
    mov al, UI_ERROR
    cmp ah, 1
    je .received
    mov bx, ui_ram_running
    cmp ah, 10                       ; busy is unrelated to the hardware rows
    je .blocked
    mov bx, ui_unset
    mov al, UI_VALUE
.blocked:
    jmp ui_pair
.received:
    call ui_pair
    mov di, UI_LINE + UI_BODY_WIDTH - 5
    mov al, [es:IRQ_TEST_COUNT]
    call ui_decimal
    mov al, UI_TEXT
    mov dl, 1
    ret

ui_progress: db 'PROGRESS',0
ui_results: db 'RESULTS',0
ui_installed: db 'Installed RAM',0
ui_banks: db 'Memory banks',0
ui_pass: db 'Pass    / 10',0
ui_bank: db 'Bank',0
ui_passed: db 'Checks passed',0
ui_errors: db 'Errors',0
ui_first: db 'First error',0
ui_mismatch: db '00000: got 00, not 00',0
ui_first_error: db 'FIRST ERROR',0
ui_address: db 'Address',0
ui_expected: db 'Expected',0
ui_got: db 'Got',0

ui_patterns: dw ui_write00, ui_verify00, ui_writeff, ui_verifyff
             dw ui_write55, ui_verify55, ui_writeaa, ui_verifyaa
             dw ui_write_addr, ui_verify_addr
ui_write00:     db 'Write 00',0
ui_verify00:    db 'Verify 00',0
ui_writeff:     db 'Write FF',0
ui_verifyff:    db 'Verify FF',0
ui_write55:     db 'Write 55',0
ui_verify55:    db 'Verify 55',0
ui_writeaa:     db 'Write AA',0
ui_verifyaa:    db 'Verify AA',0
ui_write_addr:  db 'Write address pattern',0
ui_verify_addr: db 'Verify address pattern',0

ui_route: db 'Signal path',0
ui_signal: db 'PIT ',1Ah,' PIC ',1Ah,' CPU',0
ui_timer: db 'Target rate',0
ui_frequency: db 'Channel 0, 18.2 Hz',0
ui_hardware: db 'HARDWARE',0
ui_vectors: db 'RAM0 (vectors)',0
ui_pit: db 'Timer (PIT)',0
ui_pic: db 'Controller (PIC)',0
ui_available: db 'Available',0
ui_detected: db 'Detected',0
ui_running: db 'Running',0
ui_stopped: db 'Stopped',0
ui_missing: db 'Not detected',0
ui_received: db 'Interrupts received',0
ui_irq_target: db '    / ', '0' + IRQ_TEST_TARGET,0
ui_waiting: db 'Waiting...',0
ui_ram_running: db 'RAM test active',0
