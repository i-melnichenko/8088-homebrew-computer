; TFT diagnostics. DS=ROM, ES=monitor state. ui_compose supplies AL=page,
; BL=row, DI=UI_LINE (blank), and handles the title and keyboard strip.
UI_GOOD       equ 0Ah
UI_BAD        equ 0Ch
UI_PASS_BADGE equ 2Fh
UI_BODY_WIDTH equ TFT_COLS - 2
UI_BAR_WIDTH  equ UI_BODY_WIDTH - 5    ; one space and a right-aligned 100%

; The monitor updates every 128 slices. Count only installed banks, even
; when their addresses are not contiguous. 128 KiB / 16 * 10 / 128 = 640.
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
    or byte [es:UI_ROWS+1], 00001001b ; 8, 11: progress and pass
    jmp short .counts                ; include the final block of the previous pass
.same:
    test ah, 1
    jz .block                        ; write-only slices leave both counters alone
.counts:
    or byte [es:UI_ROWS+2], 1 << 1    ; 17: successful byte checks
    mov al, [es:MEM_ERROR]
    test al, al
    jz .block
    or byte [es:UI_ROWS+2], 1 << 3    ; 19: errors
    cmp al, [es:UI_RAM_ERROR]
    je .block
    mov [es:UI_RAM_ERROR], al
    or byte [es:UI_ROWS+2], 1 << 5    ; 21: first mismatch
.block:
    or byte [es:UI_ROWS+1], 1 << 5    ; 13: current bank and address
    ret

; SI=section title, BX=11-cell status, AL=badge color.
ui_diag_heading:
    xor al, UI_HEADING
    mov [es:UI_INK_XOR], al
    inc di
    call menu_line
    mov di, UI_LINE + TFT_COLS - 11
    mov si, bx
    mov cx, 11
    rep movsb
    or byte [es:UI_LINE + TFT_COLS - 11], 80h
    mov byte [es:UI_LENGTH], TFT_COLS
    xor dl, dl
    mov al, UI_HEADING
    ret

; SI=left label, BX=right value in ROM, AL=value color.
ui_diag_pair:
    mov ah, al
    call menu_line
    mov si, bx
.end:
    lodsb
    test al, al
    jnz .end
    dec si
    mov di, UI_LINE + UI_BODY_WIDTH
.copy:
    dec si
    dec di
    mov al, [si]
    mov [es:di], al
    cmp si, bx
    ja .copy
    mov al, ah
; DI points to the first character in the colored value.
ui_diag_value:
    or byte [es:di], 80h
    xor al, UI_LABEL
    mov [es:UI_INK_XOR], al
    mov al, UI_LABEL
ui_diag_body:
    mov byte [es:UI_LENGTH], UI_BODY_WIDTH
    mov dl, 1
    ret

ui_memory:
    cmp bl, 1
    je .heading
    cmp bl, 3
    je .capacity
    cmp bl, 5
    je .banks
    cmp al, PAGE_CONFIRM
    je ui_memory_confirm
    ; A completed test has no active pass or current block.
    cmp al, PAGE_RESULT
    jne .active
    cmp bl, 8
    je .passed
    cmp bl, 10
    je .errors
    cmp bl, 13
    je .failure
    ret
.active:
    cmp bl, 8
    je .bar
    cmp bl, 11
    je .pass
    cmp bl, 13
    je .block
    cmp bl, 17
    je .passed
    cmp bl, 19
    je .errors
    cmp bl, 21
    jne .skip
.failure:
    cmp byte [es:UI_RAM_ERROR], 0
    jne .mismatch
.skip:
    ret
.heading:
    mov si, memory_title
    cmp al, PAGE_CONFIRM
    je ui_compose.heading_text
    mov bx, ui_badge_running
    cmp al, PAGE_TEST
    je .pending
    mov bx, ui_badge_stopped
    cmp al, PAGE_CANCELLED
    je .pending
    mov bx, ui_badge_pass
    mov al, UI_PASS_BADGE
    cmp byte [es:UI_RAM_ERROR], 0
    je ui_diag_heading
    mov bx, ui_badge_fail
    mov al, UI_WARNING
    jmp ui_diag_heading
.pending:
    mov al, UI_KEY
    jmp ui_diag_heading

; Reuse the installed RAM and bank list from Info, omitting the mask.
.capacity:
    mov si, info_ram
    call info_line
    mov si, ui_installed
    mov cx, UI_LINE + 5
    jmp short .align
.banks:
    mov si, info_banks
    call info_line
    mov si, ui_banks
    mov cx, UI_LINE + 10
.align:
    mov bx, UI_LINE + LCD_COLUMNS
.trim:
    dec bx
    cmp byte [es:bx], ' '
    je .trim
    mov di, UI_LINE + UI_BODY_WIDTH
.move:
    dec di
    mov al, [es:bx]
    mov [es:di], al
    dec bx
    cmp bx, cx
    jae .move
    push di
    mov di, UI_LINE
    call menu_line
    pop di
    mov al, UI_TEXT
    jmp ui_diag_value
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
    call ui_diag_decimal
    mov al, UI_LABEL
    jmp ui_diag_body
.pass:
    mov si, ui_pass
    xor bx, bx
    mov bl, [es:UI_RAM_PHASE]
    shl bx, 1
    mov bx, [ui_patterns+bx]
    mov al, UI_ACCENT
    call ui_diag_pair
    mov di, UI_LINE + 6
    mov al, [es:UI_RAM_PHASE]
    inc al
    call ui_diag_decimal
    mov al, UI_LABEL
    mov dl, 1
    ret
.block:
    mov si, ui_bank
    call menu_line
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
    mov al, UI_TEXT
    jmp ui_diag_value
.passed:
    mov si, ui_passed
    mov bx, SCREEN_BUFFER + 69
    mov ah, UI_TEXT
    jmp short .count
.errors:
    mov si, ui_errors
    mov bx, SCREEN_BUFFER + 79
    mov ah, UI_TEXT
    cmp byte [es:UI_RAM_ERROR], 0
    je .count
    mov ah, UI_BAD
.count:
    ; Reuse the seven decimal digits already formatted for the LCD.
    call menu_line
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
    jmp ui_diag_value
.mismatch:
    mov si, ui_mismatch
    mov al, UI_WARNING
    call ui_compose.section
    mov di, UI_LINE + 13
    mov dl, [es:MEM_FAIL_HI]
    mov ax, [es:MEM_FAIL_ADDR]
    call menu_hex20
    mov di, UI_LINE + 29
    mov al, [es:MEM_EXPECTED]
    call menu_hex8
    mov di, UI_LINE + 37
    mov al, [es:MEM_ACTUAL]
    call menu_hex8
    mov al, UI_WARNING
    xor dl, dl
    ret

; AL=0..100. Write decimal digits ending at ES:DI.
ui_diag_decimal:
    xor ah, ah
    mov bl, 10
.digit:
    div bl
    add ah, '0'
    mov [es:di], ah
    dec di
    xor ah, ah
    test al, al
    jnz .digit
    ret

ui_memory_confirm:
    cmp bl, 7
    je .patterns
    mov al, UI_WARNING
    mov si, memory_confirm_warning
    cmp bl, 10
    je ui_compose.section
    mov al, UI_TEXT
    mov si, ui_lost
    cmp bl, 12
    je ui_compose.section
    mov si, ui_restore
    cmp bl, 13
    je ui_compose.section
    ret
.patterns:
    mov si, ui_pattern_label
    mov bx, ui_pattern_list
    mov al, UI_TEXT
    jmp ui_diag_pair

; Only display a count for a test that actually ran. The hardware rows
; identify missing prerequisites. No TFT traffic during the IRQ wait loop.
ui_irq:
    cmp bl, 1
    je .heading
    cmp bl, 3
    je .route
    cmp bl, 5
    je .timer
    cmp bl, 7
    je .delivery
    mov si, ui_hardware
    cmp bl, 10
    je ui_compose.heading_text
    cmp bl, 12
    je .ram0
    cmp bl, 14
    je .pit
    cmp bl, 16
    je .pic
    ret
.heading:
    mov si, ui_irq_title
    mov bx, ui_badge_running
    cmp al, PAGE_IRQ_TEST
    mov al, UI_KEY
    je ui_diag_heading
    mov bx, ui_badge_pass
    mov al, UI_PASS_BADGE
    cmp byte [es:IRQ_TEST_RESULT], 0
    je ui_diag_heading
    mov al, UI_WARNING
    mov bx, ui_badge_timeout
    cmp byte [es:IRQ_TEST_RESULT], 1
    je ui_diag_heading
    mov bx, ui_badge_skipped
    jmp ui_diag_heading
.route:
    mov si, ui_route
    mov bx, ui_signal
    mov al, UI_TEXT
    jmp ui_diag_pair
.timer:
    mov si, ui_timer
    mov bx, ui_frequency
    mov al, UI_TEXT
    jmp ui_diag_pair
.ram0:
    mov si, ui_vectors
    test byte [es:RAM_BANK_MASK], 1
    jz .missing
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
    mov al, UI_TEXT
    jmp ui_diag_pair
.missing:
    mov bx, ui_missing
.bad:
    mov al, UI_BAD
    jmp ui_diag_pair
.delivery:
    mov si, ui_irq_wait
    cmp al, PAGE_IRQ_TEST
    mov al, UI_ACCENT
    je ui_compose.section
    cmp byte [es:IRQ_TEST_RESULT], 1
    jbe .count
    cmp byte [es:IRQ_TEST_RESULT], 10 ; busy is unrelated to the hardware rows
    jne .skip
    mov si, menu_irq_ram_busy
    mov al, UI_BAD
    jmp ui_compose.section
.skip:
    ret
.count:
    mov si, ui_received
    mov bx, ui_irq_target
    mov al, UI_GOOD
    cmp byte [es:IRQ_TEST_RESULT], 0
    je .received
    mov al, UI_BAD
.received:
    call ui_diag_pair
    mov di, UI_LINE + UI_BODY_WIDTH - 5
    mov al, [es:IRQ_TEST_COUNT]
    call ui_diag_decimal
    mov al, UI_LABEL
    mov dl, 1
    ret

ui_badge_running: db '  RUNNING  '
ui_badge_stopped: db '  STOPPED  '
ui_badge_pass:    db '   PASS    '
ui_badge_fail:    db '   FAIL    '
ui_badge_timeout: db '  TIMEOUT  '
ui_badge_skipped: db '  NOT RUN  '

ui_installed: db 'Installed RAM',0
ui_banks: db 'Memory banks',0
ui_pattern_label: db 'Patterns',0
ui_pattern_list: db '00  FF  55  AA  Address',0
ui_lost: db 'Stopping the test cannot restore',0
ui_restore: db 'overwritten data.',0
ui_pass: db 'Pass    / 10',0
ui_bank: db 'Bank',0
ui_passed: db 'Checks passed',0
ui_errors: db 'Errors',0
ui_mismatch: db 'First error 00000  Expected 00  Got 00',0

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

ui_irq_title: db 'IRQ0 TEST',0
ui_route: db 'Signal path',0
ui_signal: db 'PIT ',1Ah,' PIC ',1Ah,' CPU',0
ui_timer: db 'Target rate',0
ui_frequency: db 'Channel 0, 18.2 Hz',0
ui_hardware: db 'HARDWARE',0
ui_vectors: db 'RAM0 (vectors)',0
ui_pit: db 'Timer (PIT)',0
ui_pic: db 'Controller (PIC)',0
ui_available: db 'AVAILABLE',0
ui_detected: db 'DETECTED',0
ui_running: db 'RUNNING',0
ui_stopped: db 'STOPPED',0
ui_missing: db 'NOT DETECTED',0
ui_received: db 'Interrupts received',0
ui_irq_target: db '    / ', '0' + IRQ_TEST_TARGET,0
ui_irq_wait: db 'Waiting for ', '0' + IRQ_TEST_TARGET,' timer interrupts...',0
