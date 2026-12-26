; Monitor diagnostics. DS=ROM, ES=monitor state. ui_compose supplies AL=page,
; BL=row, DI=UI_LINE (blank), and handles the title and keyboard strip.
UI_RAM_TOP    equ 9
UI_BAR_WIDTH  equ UI_BODY_WIDTH - 18   ; capacity, gap, bar and percentage
UI_RAM_POS    equ UI_HELP_PTR          ; no help pane on full-width pages
UI_VERIFIED   equ 72h                  ; same green as EEPROM readback

; One row per 128 KiB bank, eight 16 KiB tiles per row. Snapshot the next
; address in 256-byte units, separately from progress across all ten passes.
ui_ram_schedule:
    ; Let an in-flight frame finish. Always include a page change, a bank
    ; boundary (also a pass change), and the first mismatch.
    cmp byte [es:UI_PENDING], 0
    je .draw
    cmp byte [es:UI_RAM_PERCENT], 0FFh
    je .draw
    mov al, [es:MEM_PHASE]
    cmp al, [es:UI_RAM_PHASE]
    jne .draw
    test word [es:MEM_ADDR], 3FFFh  ; keep completed cells visible
    jz .draw
    mov al, [es:MEM_ERROR]
    cmp al, [es:UI_RAM_ERROR]
    je .done
.draw:
    mov al, [es:MEM_ADDR+1]
    mov ah, [es:MEM_ADDR_HI]
    mov [es:UI_RAM_POS], ax
    mov al, [es:MEM_PHASE]
    cmp al, [es:UI_RAM_PHASE]
    jne .all
    mov al, [es:MEM_BLOCK_HI]         ; mark the bank just processed
    and al, 0FEh
    add al, UI_RAM_TOP
    call ui_mark
    jmp short .progress
.all:
    or word [es:UI_ROWS+1], 002AAh    ; 9, 11, 13, 15, 17
    or byte [es:UI_ROWS], 1 << 2      ; pass and pattern
.progress:
    or byte [es:UI_ROWS], 1 << 4      ; current bank and address
    call ram_bank_count
    mov bx, 640                      ; 128 KiB / 16 * 10 / 128 per bank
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
    cmp ax, [es:UI_RAM_PERCENT]       ; percent and phase are consecutive
    je .same
    mov [es:UI_RAM_PERCENT], ax
    or byte [es:UI_ROWS+2], 1 << 3    ; 19: overall progress
    jmp short .counts
.same:
    test ah, 1
    jz .done
.counts:
    or byte [es:UI_ROWS+2], 1 << 5    ; 21: counters
    mov al, [es:MEM_ERROR]
    cmp al, [es:UI_RAM_ERROR]
    je .done
    mov [es:UI_RAM_ERROR], al
    or byte [es:UI_ROWS+2], 1 << 7    ; 23: first mismatch
.done:
    ret

ui_memory:
    cmp bl, 7
    je .caption
    cmp bl, UI_RAM_TOP
    jb .top
    cmp bl, 17
    jbe ui_ram_grid
    cmp bl, 19
    je .bar
    cmp al, PAGE_RESULT
    jne .live
    cmp byte [es:UI_RAM_ERROR], 0
    je .skip
    mov si, ui_first_error
    cmp bl, 21
    je ui_caption
    mov si, ui_address
    cmp bl, 23
    je .mismatch
    ret
.live:
    cmp bl, 21
    je .counts
    cmp bl, 23
    jne .skip
    mov si, ui_first
    cmp byte [es:UI_RAM_ERROR], 0
    jne .mismatch
.skip:
    ret
.top:
    cmp al, PAGE_RESULT
    jne .active
    mov si, ui_passed
    cmp bl, 2
    je .passed
    mov si, ui_errors
    cmp bl, 4
    jne .skip
    call ui_copy
    jmp .errors
.passed:
    call ui_copy
    mov di, UI_LINE + UI_BODY_WIDTH
    mov bx, MEM_OK
    call .number
    mov al, UI_VALUE
    jmp ui_value
.active:
    cmp bl, 2
    je .pass
    cmp bl, 4
    je .block
    ret
.caption:
    mov si, ui_ram_map
    call ui_caption
    mov di, UI_LINE + UI_BODY_WIDTH
    mov si, ui_ram_scale
    call ui_right
    mov byte [es:di], UI_TOGGLE
    mov byte [es:UI_INK_XOR], UI_RULE ^ UI_TEXT
    mov al, UI_TEXT
    ret
.bar:
    mov si, info_ram
    call info_line
    mov byte [es:UI_LINE+3], UI_TOGGLE
    mov byte [es:UI_INK_XOR], UI_TEXT ^ UI_VALUE
    mov di, UI_LINE + 13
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
    mov al, UI_TEXT
    jmp ui_body
.pass:
    mov si, ui_pass
    call ui_copy
    xor bx, bx
    mov bl, [es:UI_RAM_PHASE]
    and bl, 0FEh                    ; two passes share each pattern
    mov si, [ui_patterns+bx]
    mov di, UI_LINE + UI_BODY_WIDTH
    call ui_right
    mov si, ui_write
    test byte [es:UI_RAM_PHASE], 1
    jz .verb
    mov si, ui_verify
.verb:
    call ui_right
    mov al, UI_VALUE
    call ui_value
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
.counts:
    mov si, ui_counts
    call ui_copy
    mov di, UI_LINE + 18
    mov bx, MEM_OK
    call .number
    cmp byte [es:UI_RAM_ERROR], 0
    jne .errors
    mov byte [es:di-1], UI_TOGGLE
    mov byte [es:UI_LINE+18], UI_TOGGLE
.errors:
    mov di, UI_LINE + UI_BODY_WIDTH
    mov bx, MEM_BAD
    call .number
    mov al, UI_VALUE
    cmp byte [es:UI_RAM_ERROR], 0
    je ui_value
    mov al, UI_ERROR
    jmp ui_value

; ES:BX=counter. Write up to seven digits and two separators before ES:DI.
.number:
    push di
    sub di, 9
    mov ax, [es:bx]
    mov dx, [es:bx+2]
    call menu_decimal7
    lea bx, [di-1]
    pop di
    dec di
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
    mov cx, 8
.zero:
    inc di
    cmp byte [es:di], '0'
    je .pad
    cmp byte [es:di], ','
    jne .ready
.pad:
    mov byte [es:di], ' '
    loop .zero
    inc di
.ready:
    ret
.mismatch:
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

; BL=screen row. As on BIOS Update, a tile is three glyphs preceded by
; a color-switching gap. Never show banks beyond the first missing chip.
ui_ram_grid:
    sub bl, UI_RAM_TOP
    test bl, 1
    jnz .skip
    cmp bl, [es:RAM_BLOCKS]
    jb .present
.skip:
    ret
.present:
    mov dl, bl
    xor ax, ax
    call menu_hex20
    inc di
    xor bh, bh
    mov ah, bl
    xor al, al
    mov bp, [es:UI_RAM_POS]
    sub bp, ax                       ; signed distance to the end of progress
    shr bx, 1
    mov ch, [es:MEM_BAD_CELLS+bx]
    mov cl, 8
    mov dl, UI_VALUE
    mov bh, [es:UI_RAM_PHASE]
    cmp bh, 10
    jne .phase
    mov bp, 512                      ; completed test, including the final bank
    dec bh
.phase:
    and bh, 1                        ; 0=write, 1=verify
    mov al, UI_VERIFIED
    test ch, ch
    jz .colors
    ; A row with faults reserves its second color for red. Show progress
    ; with shaded and solid cells in the current pass color.
    mov al, UI_ERROR
    add dl, bh                       ; blue on write, green on verify
    xor bh, bh
.colors:
    xor al, dl
    mov [es:UI_INK_XOR], al
    mov si, dx                       ; starting attribute, also the base tile ink
.cell:
    mov ax, si
    mov dh, al
    mov ax, 0B0B0h
    mov bl, al
    test ch, 1
    jz .normal
    mov dh, UI_ERROR
    mov ax, ('!' << 8) | 0DBh
    mov bl, al
    jmp short .emit
.normal:
    test bh, bh
    jz .write
    cmp bp, 64
    jl .full
    mov dh, UI_VERIFIED
    jmp short .full
.write:
    cmp bp, 64
    jl .partial
.full:
    mov ax, 0DBDBh
    mov bl, al
    jmp short .emit
.partial:
    test bp, bp
    jle .emit
    mov al, 0B1h
    cmp bp, 22
    jb .emit
    mov ax, 0B1DBh
    cmp bp, 43
    jb .emit
    mov ah, 0DBh
    mov bl, 0B1h
.emit:
    cmp dl, dh
    je .gap
    mov byte [es:di], UI_TOGGLE
    mov dl, dh
.gap:
    inc di
    stosw
    mov al, bl
    stosb
    sub bp, 64
    shr ch, 1
    dec cl
    jnz .cell
    mov ax, si
    jmp ui_body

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

ui_ram_map: db 'RAM MAP',0
ui_ram_scale: db ' 16 KiB per cell',0
ui_passed: db 'Checks passed',0
ui_address: db 'Address',0
ui_pass: db 'Pass    / 10',0
ui_bank: db 'Bank',0
ui_counts: db 'Passed              '
ui_errors: db 'Errors',0
ui_first: db 'First error',0
ui_mismatch: db '00000: got 00, not 00',0
ui_first_error: db 'FIRST ERROR',0

ui_patterns: dw ui_00, ui_ff, ui_55, ui_aa, ui_address_pattern
ui_00: db '00',0
ui_ff: db 'FF',0
ui_55: db '55',0
ui_aa: db 'AA',0
ui_address_pattern: db 'address pattern',0
ui_write: db 'Write ',0
ui_verify: db 'Verify ',0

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
