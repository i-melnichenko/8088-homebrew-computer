; Smart IO, CS6. One foreground step per idle pass or INT 16h
; poll. Never spin on a peripheral or access the expansion bus from IRQs.
; ES = relocated BIOS state, DS = ROM. Clobbers AX/BX/CX/DX/SI and flags.
SMART_KEY_RECORD   equ 1Ch           ; followed by three payloads 20h..5Fh
SMART_FLAGS_RECORD equ 1Ah
SMART_PROBE   equ 0F7h               ; D7h, assert IRQ until next command
SMART_ARM     equ 0F9h               ; D9h, assert IRQ when a key is ready
SMART_SLEEP   equ 0FDh               ; D9h received, U8 contains no key
SMART_POLL    equ 60h
SMART_TRIES   equ 192
SMART_TICKS   equ 4                  ; about 220 ms on boards with IRQ0
SMART_IRQ_OFFER  equ 04h             ; reserved idle status in F1/F5 only
SMART_IRQ1       equ 1 << 1          ; D2 + JP5 (Rev 1.2)
SMART_IRQ5       equ 1 << 5          ; D2 + JP3
SMART_IRQ6       equ 1 << 6          ; D2 + JP4
SMART_IRQ_LINES  equ SMART_IRQ1 | SMART_IRQ5 | SMART_IRQ6
SMART_IRQ_POLL   equ 1               ; no further probe until next handshake
SMART_IRQ_LISTEN equ 2               ; temporarily unmasked for delivery test
SMART_IRQ_ON     equ 3               ; INT 09h, 0Dh or 0Eh actually received

; Release only the PIC line we acquired. F0h/F2h also releases U2.
smart_irq_reset:
    cmp byte [es:SMART_LINE], 0
    je .clear
    push ax
    in al, PIC_MASK
    or al, [es:SMART_LINE]
    out PIC_MASK, al
    mov byte [es:SMART_LINE], 0
    pop ax
.clear:
    mov byte [es:SMART_IRQ], 0
    mov byte [es:SMART_WAKE], 0
    ret

smart_keyboard_drain:
    mov byte [es:SMART_DRAIN], 1
    call smart_keyboard_step
    mov byte [es:SMART_DRAIN], 0
    ret

; Collect the events that the module holds, as INT 09h does on a PC, so that
; the modifiers in the BDA are current. A busy module ends the wait early.
smart_keyboard_sync:
    mov byte [es:SMART_SYNC], 1
    mov di, 64
.step:
    push di
    call smart_keyboard_step
    pop di
    cmp byte [es:SMART_SESSION], 0
    je .done
    cmp byte [es:SMART_SYNC], 0
    je .done
    dec di
    jnz .step
.done:
    ret

; With a display burst pending, finish an in-flight key without issuing
; another request. Keyboard-only sessions never wait for the renderer.
smart_keyboard_monitor:
    cmp byte [es:SMART_SESSION], SMART_DISPLAY
    jne .check
    cmp byte [es:UI_PENDING], 0
    je .check
    cmp byte [es:SMART_PHASE], SMART_READY
    jne smart_keyboard_drain
.check:
    call keyboard_peek               ; let the menu handle its pending key first
    jc smart_keyboard_step
    ret

; A guest can peek at the same key indefinitely. Advance the link even
; with a full BDA ring so Ctrl+Alt+Del can reach keyboard_event.
smart_keyboard_step:
    cmp byte [es:SMART_SETTLE], 0
    je .sample
    dec byte [es:SMART_SETTLE]
.return:
    ret
.sample:
    mov bl, [es:SMART_PHASE]
    test bl, bl
    jz .hello
    cmp bl, SMART_READY
    je .poll
    cmp bl, SMART_SLEEP
    je .sleep
    in al, SMART_IO_PORT
    mov ah, al
    in al, SMART_IO_PORT
    cmp al, ah
    jne .stale
    cmp bl, SMART_HELLO
    je .hello_reply
    cmp bl, SMART_KEYS
    je .text_reply

    cmp bl, SMART_DISPLAY
    je .display_reply
    cmp bl, SMART_PROBE
    je .probe_reply
    cmp bl, SMART_ARM
    je .arm_reply

    ; The response tag must echo the alternating command bit. Never
    ; consume an old latch value twice, even if both keys are identical.
    rol ah, 1
    xor ah, bl
    test ah, 1
    jnz .stale
    and al, 7Fh
    cmp al, 7Fh                      ; floating FFh
    je .stale
    cmp byte [es:SMART_DRAIN], 0
    je .keyboard
    mov byte [es:SMART_PHASE], SMART_READY
    jmp smart_key_enqueue
.keyboard:
    cmp al, SMART_IRQ_OFFER
    je .offer
.keep_polling:
    push ax
    mov al, bl
    xor al, 1
    call .send
    pop ax
    jmp smart_key_enqueue
.hello_reply:
    cmp al, 4Bh
    jne .absent
    mov al, [es:SMART_REQUEST]
    cmp byte [es:SMART_TEXT_ONLY], 0
    je .send
    mov al, SMART_KEYS
    jmp .send
.display_reply:
    cmp al, 0D5h
    jne .stale
    mov byte [es:SMART_SESSION], SMART_DISPLAY
    mov byte [es:SMART_PHASE], SMART_READY
    call smart_modifiers_reset
    call video_driver_resume
    jmp debug_driver_arm
.text_reply:
    cmp al, 0C2h
    jne .stale
    mov byte [es:SMART_SESSION], SMART_KEYS
    call smart_modifiers_reset
.poll:
    mov al, SMART_POLL
    jmp .send

; Test only after a capability advertisement and a working IRQ0 POST.
; Require one new masked IR1/IR5/IR6 request and an actual delivered IRQ.
.offer:
    cmp byte [es:SMART_IRQ], SMART_IRQ_ON
    je .arm
    cmp byte [es:SMART_IRQ], 0
    jne .keep_polling
    mov byte [es:SMART_IRQ], SMART_IRQ_POLL
    RUNTIME_ENTER
    test byte [es:RT_FLAGS], RT_TIMER
    RUNTIME_LEAVE
    jz .keep_polling
    in al, PIC_MASK
    and al, SMART_IRQ_LINES
    cmp al, SMART_IRQ_LINES
    jne .skip_probe
    call .irr
    jnz .skip_probe
    mov byte [es:SMART_PROBE_LEFT], 12
    mov al, SMART_PROBE
    jmp .send
.skip_probe:
    mov al, SMART_IRQ_OFFER
    jmp .keep_polling
.irr:
    mov al, 0Ah                      ; OCW3 read IRR, not ISR
    out PIC_COMMAND, al
    in al, PIC_COMMAND
    and al, SMART_IRQ_LINES
    ret
.probe_reply:
    cmp al, 0D7h
    jne .stale
    cmp byte [es:SMART_IRQ], SMART_IRQ_LISTEN
    je .delivery
    call .irr
    jz .pending
    mov ah, al
    dec ah
    test al, ah                      ; x & (x - 1) must be zero for one line
    jnz .failed_probe                ; ambiguous wiring or another source
    mov [es:SMART_LINE], al
    mov byte [es:SMART_WAKE], 0
    mov byte [es:SMART_IRQ], SMART_IRQ_LISTEN
    not al
    mov ah, al
    in al, PIC_MASK
    and al, ah
    out PIC_MASK, al
    ret
.delivery:
    cmp byte [es:SMART_WAKE], 0
    je .pending
    mov byte [es:SMART_IRQ], SMART_IRQ_ON
    jmp short .resume
.pending:
    dec byte [es:SMART_PROBE_LEFT]
    jnz .return
.failed_probe:
    call smart_irq_reset
    mov byte [es:SMART_IRQ], SMART_IRQ_POLL
.resume:
    cmp byte [es:SMART_DRAIN], 0
    je .poll                         ; both F7h and F9h restart at 60h
    mov byte [es:SMART_PHASE], SMART_READY
    ret
.arm:
    mov byte [es:SMART_WAKE], 0      ; an edge can precede the D9h sample
    mov al, SMART_ARM
    jmp .send
.arm_reply:
    cmp al, 0D9h
    jne .stale
    mov byte [es:SMART_PHASE], SMART_SLEEP
.sleep:
    ; A video/disk transfer can replace F9h without consuming a key.
    cmp byte [es:SMART_DRAIN], 0
    jne .resume
    cmp byte [es:SMART_WAKE], 0
    jne .poll
    dec byte [es:SMART_RETRIES]      ; watchdog even if IRQ0 also stopped
    jz .poll
    call .ticks
    sub ax, [es:SMART_START_TICK]
    cmp ax, SMART_TICKS
    jae .poll
    mov byte [es:SMART_SYNC], 0
    ret
.absent:
    mov byte [es:SMART_SESSION], 0
    ; U4 retains F0h even if ESP32 is still booting. Check occasionally
    ; without blocking the UART or repeatedly writing an empty slot.
    mov byte [es:SMART_SETTLE], 16
    ret
.stale:
    dec byte [es:SMART_RETRIES]      ; fallback when PIT/IRQ0 unavailable
    jz .hello
    ; A graphics frame can outlast the keyboard watchdog. Allow a few
    ; double samples before F0h would discard the entire bitmap.
    cmp byte [es:VIDEO_GRAPHICS], 0
    je .watchdog
    cmp byte [es:SMART_RETRIES], SMART_TRIES - 4
    ja .return
.watchdog:
    call .ticks
    sub ax, [es:SMART_START_TICK]
    cmp ax, SMART_TICKS
    jb .return
.hello:
    call video_end_graphics
    mov byte [es:SMART_SESSION], 0
    ; Preserve OS video geometry through outages. In the monitor a failed
    ; F5 still permits F1 input. A later disconnect enables discovery again.
    cmp byte [es:OS_RUNNING], 0
    jne .start
    cmp bl, SMART_IDLE
    je .start
    mov byte [es:SMART_TEXT_ONLY], 0
    cmp bl, SMART_DISPLAY
    jne .start
    mov byte [es:SMART_TEXT_ONLY], 1
.start:
    call smart_irq_reset
    mov al, SMART_HELLO
.send:
    out SMART_IO_PORT, al
    mov [es:SMART_PHASE], al
    mov byte [es:SMART_RETRIES], SMART_TRIES
    mov byte [es:SMART_SETTLE], 3    ; leave foreground time for U4 -> U8
    call .ticks
    mov [es:SMART_START_TICK], ax
    ret
.ticks:
    RUNTIME_ENTER
    mov ax, [es:RT_TICKS]
    RUNTIME_LEAVE
    ret

; AL = seven-bit payload. Deliver PC-style keys through the same BDA
; ring as UART input. 00..04 are statuses/reserved, never keystrokes.
; A record carries 16 bits: any other key, or the modifiers. Bit 4 of its
; first payload marks a repeat of a held key.
smart_key_enqueue:
    cmp al, 1Fh                      ; F12, including boards without D4
    je debug_request
    mov dl, [es:SMART_RECORD]
    mov byte [es:SMART_RECORD], 0    ; any other payload ends a record
    test dl, dl
    jz .single
    mov ah, al
    sub ah, 20h
    cmp ah, 40h
    jae .single
    mov bx, [es:SMART_VALUE]
    mov cl, 6
    shl bx, cl
    sbb ch, ch                       ; the third payload moves the mark into CF
    or bl, ah
    mov [es:SMART_VALUE], bx
    dec dx
    test dl, 3
    jz .complete
.expect:
    mov [es:SMART_RECORD], dl
    ret
.complete:
    mov ax, bx
    test dl, dl
    js smart_modifiers
    test ax, ax
    jz smart_break
    test ch, ch
    jz .key
    ; Drop a repeat while the program has not read the key before it.
    ; Nothing is then left to process after the release.
    mov si, ax
    call keyboard_peek
    mov ax, si
    jnc .dropped
.key:
    jmp keyboard_event
.dropped:
    ret
.single:
    mov dl, 3
    cmp al, SMART_KEY_RECORD
    je .expect
    mov dl, 83h
    cmp al, SMART_FLAGS_RECORD
    je .expect
    cmp al, 20h
    jae .ascii
    cmp al, 08h
    je .ascii
    cmp al, 09h
    je .ascii
    cmp al, 0Dh
    je .ascii
    cmp al, 1Bh
    je .ascii
    mov bx, smart_extended
    cs xlat
    test al, al
    jz .idle
    mov ah, al
    xor al, al
    cmp ah, 45h                      ; F1..F10
    jb .extended
    mov al, 0E0h                     ; gray navigation keys
.extended:
    jmp keyboard_enqueue
.ascii:
    call api_key_scan
    jmp keyboard_enqueue
.idle:
    mov [es:SMART_SYNC], al
    ret

; A new session starts without modifiers. The module then sends any that
; are active.
smart_modifiers_reset:
    xor ax, ax
    mov [es:SMART_RECORD], al
; AL=0040:0017. AH=0040:0018 with the right Ctrl and Alt keys in bits 2..3,
; which belong to 0040:0096 together with the mark of an enhanced keyboard.
smart_modifiers:
    push es
    LOAD_BDA dx
    mov es, dx
    mov dl, ah
    and dl, 0Ch
    or dl, 10h
    mov [es:0496h], dl
    and ah, 0F3h
    mov [es:0417h], ax
    pop es
    ret

; Ctrl+Break empties the ring, calls INT 1Bh and leaves a zero word.
smart_break:
    push es
    LOAD_BDA dx
    mov es, dx
    mov byte [es:0471h], 80h
    mov dx, [es:041Ah]
    mov [es:041Ch], dx
    pop es
    int 1Bh
    xor ax, ax
    jmp keyboard_enqueue
smart_extended:
    db 0,0,0,0,0,48h,50h,4Bh       ; 05..07 up/down/left
    db 0,0,4Dh,47h,4Fh,0           ; 0A..0C right/home/end
    db 49h,51h,52h,53h              ; 0E..11 PgUp/PgDn/Insert/Delete
    db 3Bh,3Ch,3Dh,3Eh,3Fh,40h,41h,42h ; 12..19 F1..F8
    db 0,0,0,43h,44h                ; 1D..1E F9..F10

; INT 16h/AH=80h. Read held Smart IO arrows and F1 (also Shift in 13h)
; without consuming keys. The 4Dh reply always has bit 7 set.
smart_graphics_keys:
    cmp byte [es:VIDEO_GRAPHICS], 0
    je api_error
    call smart_park
    cmp byte [es:VIDEO_GRAPHICS], 0
    je api_error
    mov ax, 7FE4h
    call smart_fast_exchange
    jc .timeout
    mov al, 9Dh
    out SMART_IO_PORT, al
    mov cx, 0FFFFh
.poll:
    in al, SMART_IO_PORT
    mov ah, al
    and al, 0E0h
    cmp al, 0A0h
    jne .retry
    in al, SMART_IO_PORT
    cmp al, ah
    je .latched
.retry:
    loop .poll
    jmp .timeout
.latched:
    and ax, 1Fh
    mov [ss:bp-2], ax
    jmp api_board_ok
.timeout:
    call smart_link_failed
    jmp api_error
