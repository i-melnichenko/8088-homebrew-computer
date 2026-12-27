; Startup terminal. The early, stackless probe already reported RAM on
; UART. Replay its actual bank mask once the first stack and video work.
; DS=ROM, ES=monitor state, SS=working bank. May clobber all general regs.
POST_LOGO      equ 1
POST_SUBTITLE  equ 7
POST_HEADING   equ 9
POST_RAM_FIRST equ 10
POST_RAM_TOTAL equ 15
POST_PIC       equ 17
POST_PIT       equ 18
POST_COUNTER   equ 19
POST_TIMER     equ 20
POST_UART      equ 21
POST_WARNING   equ 22
POST_PROMPT    equ 23
POST_BOOT      equ 24
POST_TEXT_INK  equ 07h
POST_WHITE     equ 0Fh
POST_CYAN      equ 0Bh
POST_GREEN     equ 0Ah
POST_AMBER     equ 0Eh
POST_RED       equ 0Ch

; Give a ready display a bounded chance before probing the interrupt
; hardware. Stop at the handshake, before negotiating keyboard IRQs.
; No display is required. The monitor continues discovery after POST.
post_video_start:
    mov word [ss:RT_TICKS], 0        ; link watchdog before runtime_initialize
    mov cx, 64
.poll:
    push cx
    call smart_keyboard_monitor
    call video_monitor_poll
    pop cx
    cmp byte [es:VIDEO_ACTIVE], 0
    jne ui_schedule
    cmp byte [es:SMART_SESSION], 0
    jne .done
    loop .poll
.done:
    ret

; AL=last complete result row. Never issue the next row until its
; hardware probe returns. Stop on link loss instead of waiting for it.
post_through:
.next:
    cmp byte [es:UI_PENDING], 0
    je .done
    push ax
    call video_menu_ready
    jnz .offline
    call ui_step.ready
    pop ax
    cmp [es:UI_ROW], al
    jb .next
    cmp byte [es:UI_LENGTH], 0
    jne .next
.done:
    ret
.offline:
    pop ax
    ret

; RAM0 is required before the monitor can run. Empty sockets at the end
; are allowed. Direct boot still requires both verified IRQ paths.
post_check_results:
    cmp byte [es:RAM_SKIPPED], 0
    jne .done
    cmp byte [ss:RT_FLAGS], RT_TIMER | RT_UART
    jne .done
    mov byte [es:POST_PASSED], 1
.done:
    ret

; BL=row, ES:DI=blank row. Use normal text attributes, no menu bars.
ui_post:
    cmp bl, POST_SUBTITLE
    jb post_logo
    je .subtitle
    cmp bl, POST_HEADING
    je .heading
    cmp bl, POST_RAM_FIRST
    jb .skip
    cmp bl, POST_RAM_FIRST + 5
    jb .bank
    cmp bl, POST_RAM_TOTAL
    je .total
    cmp bl, POST_PIC
    jb .skip
    cmp bl, POST_UART
    jbe .hardware
    cmp bl, POST_WARNING
    je .warning
    mov si, .keys
    cmp bl, POST_PROMPT
    je .shortcut
    cmp bl, POST_BOOT
    jne .skip
    cmp byte [es:POST_PASSED], 1
    jne .skip
    mov si, .boot
.shortcut:
    mov byte [es:UI_INK_XOR], POST_WHITE ^ POST_CYAN
    jmp short .center
.subtitle:
    mov si, .computer
.center:
    add di, 2
    jmp short .white
.heading:
    mov si, .title
    call ui_copy
    mov di, UI_LINE + UI_BODY_WIDTH
    mov si, .version
    call ui_right
    mov byte [es:di-1], UI_TOGGLE
    mov byte [es:UI_INK_XOR], POST_WHITE ^ POST_TEXT_INK
    mov al, POST_WHITE
    jmp ui_body
.skip:
    ret
.warning:
    cmp byte [es:POST_PASSED], 0
    jne .skip
    mov si, .timer_required
    test byte [ss:RT_FLAGS], RT_TIMER
    jz .error
    mov si, .gap
    cmp byte [es:RAM_SKIPPED], 0
    jne .error
    mov si, .paused
.error:
    add di, 7
    call ui_copy
    mov al, POST_RED
    jmp ui_body
.white:
    call ui_copy
    mov al, POST_WHITE
    jmp ui_body
.bank:
    sub bl, POST_RAM_FIRST
    xor bh, bh
    shl bx, 1
    mov si, [post_banks + bx]
    call ui_copy
    ; RAM_BLOCKS counts 64 KiB halves. BX is twice the bank number.
    cmp bl, [es:RAM_BLOCKS]
    jb .ok
    mov cl, bl
    shr cl, 1
    mov al, [es:RAM_SKIPPED]
    shr al, cl
    jz .empty
    test al, 1
    jnz .skipped
    jmp .missing
.empty:
    mov bx, .empty_text
    mov ah, POST_TEXT_INK
    jmp .result
.total:
    mov si, info_ram
    call info_line
    mov si, UI_LINE + 4              ; skip the Info label
    mov bx, UI_LINE + MENU_FIELD
    mov di, UI_LINE + UI_BODY_WIDTH
    call ui_right_field
    mov bx, di
    mov di, UI_LINE
    mov si, .memory
    call ui_copy
    mov ah, POST_WHITE
    jmp .dots
.hardware:
    mov si, .pic
    cmp bl, POST_PIC
    je .check_pic
    mov si, .pit
    cmp bl, POST_PIT
    je .check_pit
    mov si, .counter
    cmp bl, POST_COUNTER
    je .check_counter
    mov si, .timer
    cmp bl, POST_TIMER
    je .check_timer
    mov si, .uart
    call ui_copy
    cmp byte [es:PIC_PRESENT], 0
    je .skipped
    test byte [ss:RT_FLAGS], RT_UART
    jnz .ok
    jmp short .failed
.check_pic:
    call ui_copy
    cmp byte [es:PIC_PRESENT], 1
    je .ok
    jmp short .missing
.check_pit:
    call ui_copy
    cmp byte [es:PIT_PRESENT], 1
    je .ok
.missing:
    mov bx, .absent
    jmp short .red
.check_counter:
    call ui_copy
    cmp byte [es:PIT_PRESENT], 0
    je .skipped
    cmp byte [es:PIT_RUNNING], 1
    je .ok
    mov bx, .stopped
    jmp short .red
.check_timer:
    call ui_copy
    cmp byte [es:PIC_PRESENT], 0
    je .skipped
    cmp byte [es:PIT_RUNNING], 0
    je .skipped
    test byte [ss:RT_FLAGS], RT_TIMER
    jnz .ok
.failed:
    mov bx, .fail
.red:
    mov ah, POST_RED
    jmp short .result
.skipped:
    mov bx, .skip_text
.amber:
    mov ah, POST_AMBER
    jmp short .result
.ok:
    mov bx, .pass
    mov ah, POST_GREEN
.result:
    push di
    mov si, bx
    mov di, UI_LINE + UI_BODY_WIDTH
    call ui_right
    mov bx, di
    pop di
.dots:
    mov cx, bx
    sub cx, di
    dec cx
    mov al, '.'
    rep stosb
    mov byte [es:di], UI_TOGGLE
    xor ah, POST_TEXT_INK
    mov [es:UI_INK_XOR], ah
    mov al, POST_TEXT_INK
    jmp ui_body

.computer:  db 'H O M E B R E W   C O M P U T E R',0
.title:     db 'Power-On Self Test',0
.version:   db 'BIOS ', BIOS_VERSION,' Rev2',0
.memory:    db 'Usable RAM ',0
.pic:       db '8259A mask register ',0
.pit:       db '8254 status readback ',0
.counter:   db '8254 counter 0 ',0
.timer:     db 'IRQ0 timer delivery ',0
.uart:      db 'IRQ4 UART loopback ',0
.pass:      db 'OK',0
.empty_text: db 'EMPTY',0
.absent:    db 'FAIL/ABSENT',0
.stopped:   db 'STOPPED',0
.fail:      db 'FAIL',0
.skip_text: db 'SKIP',0
.timer_required: db 'Disk boot requires IRQ0.',0
.gap:            db 'RAM gap. Check chip order.',0
.paused:         db 'POST failed. Boot paused.',0
.keys:           db 'Press',UI_TOGGLE,'F2 or DEL',UI_TOGGLE,'to enter BIOS Setup',0
.boot:           db 'Press',UI_TOGGLE,'any other key',UI_TOGGLE,'to boot',0

; BL=row, ES:DI=blank row. Four five-cell digits with two-cell gaps.
; The zero and eight share their top, bottom and vertical strokes.
post_logo:
    sub bl, POST_LOGO
    cmp bl, 5
    jae .done
    add di, 6
    xor bh, bh
    shl bx, 1
    mov bx, [.rows+bx]
    mov cx, 4
.digit:
    mov si, bx
    cmp cx, 3
    jne .draw
    cmp si, .middle
    jne .draw
    mov si, .sides
.draw:
    ; Always copy exactly five cells, independent of the glyph bytes.
    movsw
    movsw
    movsb
    add di, 2
    loop .digit
    mov al, POST_CYAN
    jmp ui_body
.done:
    ret
.rows:   dw .top, .sides, .middle, .sides, .bottom
.top:    db 0DCh,0DBh,0DBh,0DBh,0DCh    ; ▄███▄
.sides:  db 0DBh,'   ',0DBh             ; █   █
.middle: db 0DEh,0DBh,0DBh,0DBh,0DDh    ; ▐███▌
.bottom: db 0DFh,0DBh,0DBh,0DBh,0DFh    ; ▀███▀
