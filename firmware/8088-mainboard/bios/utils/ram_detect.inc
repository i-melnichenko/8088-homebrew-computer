; Stackless early POST. BP=usable bank mask; PIC/PIT untouched.
%macro POST_TEXT 1
    mov si, %1
%%next:
    lodsb
    test al, al
    jz %%done
    mov ah, al
    mov dx, UART_LSR
%%wait:
    in al, dx
    test al, UART_LSR_THR_EMPTY
    jz %%wait
    mov al, ah
    mov dx, UART_THR
    out dx, al
    jmp %%next
%%done:
%endmacro

; Each 128 KiB chip has a unique pair of marks based on its base segment.
POST_LOW_MARK  equ 20h
POST_HIGH_MARK equ 70h

ram_detect:
    ; Inline UART initialization: no stack exists yet.
    mov dx, UART_LCR
    mov al, UART_LCR_8N1
    out dx, al
    mov dx, UART_IER
    xor al, al
    out dx, al
    mov dx, UART_LCR
    mov al, UART_LCR_DLAB + UART_LCR_8N1
    out dx, al
    mov dx, UART_DLL
    mov al, UART_DIVISOR
    out dx, al
    mov dx, UART_DLM
    xor al, al
    out dx, al
    mov dx, UART_LCR
    mov al, UART_LCR_8N1
    out dx, al
    mov dx, UART_FCR
    mov al, UART_FCR_ENABLE
    out dx, al
    mov dx, UART_MCR
    mov al, 03h
    out dx, al
    POST_TEXT post_banner
    ; DX is the current bank segment. Stop probing at the first hole.
    xor dx, dx
; Distinct samples for A0..A15, both ends and both halves of each chip.
; Fill first, then verify: immediate write/read alone can hide address aliases.
.probe:
    mov es, dx
    mov di, 2
.half_write:
    mov si, post_offsets
    mov cx, (post_offsets_end - post_offsets) / 2
    mov al, dh
    add al, 31h
.write:
    mov bx, [si]
    add si, 2
    mov [es:bx], al
    inc al
    loop .write
    mov ax, es
    add ax, 1000h
    mov es, ax
    dec di
    jnz .half_write
    mov di, 2
    mov es, dx
.half_verify:
    mov si, post_offsets
    mov cx, (post_offsets_end - post_offsets) / 2
    mov al, dh
    add al, 31h
.verify:
    mov bx, [si]
    add si, 2
    cmp [es:bx], al
    jne .failed
    not al
    mov [es:bx], al
    mov ah, [post_offsets]          ; ROM read breaks floating-bus write echo
    cmp [es:bx], al
    jne .failed
    not al
    inc al
    loop .verify
    mov ax, es
    add ax, 1000h
    mov es, ax
    dec di
    jnz .half_verify
    ; Mark both halves distinctly. Recheck all marks after the last
    ; probe so a mirrored chip cannot be counted twice, even across banks.
    mov es, dx
    mov al, dh
    add al, POST_LOW_MARK
    mov [es:0], al
    mov ax, dx
    add ax, 1000h
    mov es, ax
    mov al, dh
    add al, POST_HIGH_MARK
    mov [es:0], al
    mov es, dx
    sub al, POST_HIGH_MARK - POST_LOW_MARK
    cmp [es:0], al
    jne .failed
    add dx, 2000h
    cmp dx, RAM_END >> 4
    jb .probe
.failed:
    mov cx, dx                      ; exclusive end of candidate banks
    xor di, di
    xor bp, bp
    mov bx, post_banks
.report:
    POST_TEXT [bx]
    cmp di, cx
    jae .bad
    mov es, di
    mov ax, di
    add ah, POST_LOW_MARK
    cmp [es:0], ah
    jne .bad
    mov ax, di
    add ax, 1000h
    mov es, ax
    add ah, POST_HIGH_MARK - 10h    ; AX already includes the upper half
    cmp [es:0], ah
    jne .bad
    shl bp, 1
    inc bp
    POST_TEXT post_ok
    add bx, 2
    add di, 2000h
    cmp di, RAM_END >> 4
    jb .report
    jmp short .ready
.bad:
    POST_TEXT post_fail
    test bp, bp
    jz .no_ram
.ready:
    xor ax, ax
    mov es, ax
    jmp ram_detected
.no_ram:
    POST_TEXT post_no_ram
.halt:
    hlt
    jmp .halt

post_offsets: dw 0, 1, 2, 4, 8, 10h, 20h, 40h, 80h, 100h, 200h
              dw 400h, 800h, 1000h, 2000h, 4000h, 8000h, 0FFFFh
post_offsets_end:
post_banner: db 13,10,'8088 REV2 RAM POST',13,10,0
post_banks: dw post_bank0, post_bank1, post_bank2, post_bank3, post_bank4
post_bank0: db 'RAM0 00000-1FFFF ',0
post_bank1: db 'RAM1 20000-3FFFF ',0
post_bank2: db 'RAM2 40000-5FFFF ',0
post_bank3: db 'RAM3 60000-7FFFF ',0
post_bank4: db 'RAM4 80000-9FFFF ',0
post_ok: db 'OK',13,10,0
post_fail: db 'FAIL/ABSENT',13,10,0
post_no_ram: db 'RAM0 REQUIRED - HALTED',13,10,0
