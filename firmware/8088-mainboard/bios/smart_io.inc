; Smart IO mailbox shared by keyboard, storage, debugger and optional video.
; All arbitration is foreground-only. A session is live only after its own
; reply, not merely a successful F0 probe or the presence of a video driver.
%include "smart_link.inc"

; AL=request, AH=expected reply. Leave time between samples, pump UART
; even on a lost reply. Preserves BX, SI, DI, BP. CF=timeout.
smart_exchange:
    out SMART_IO_PORT, al
smart_exchange_wait:
    mov dx, 95
.wait:
    mov cx, 128
.delay:
    loop .delay
    in al, SMART_IO_PORT
    cmp al, ah
    jne .again
    in al, SMART_IO_PORT
    cmp al, ah
    je .done                         ; CF clear
.again:
    test dl, 3
    jnz .retry
    call runtime_pump
.retry:
    dec dx
    jnz .wait
    stc
.done:
    ret

; F5 control words share the same mailbox with keyboard and debugger.
SMART_PARK    equ 49h

; Leave D5h in the reply latch after draining any outstanding key.
smart_park:
    mov ax, (SMART_CONTROL << 8) | SMART_PARK
    jmp smart_send_word

; A lost F5 session closes the graphics page.
smart_link_failed:
    call video_end_graphics
    mov byte [es:SMART_SESSION], 0
    mov byte [es:SMART_PHASE], SMART_IDLE
    mov byte [es:SMART_SETTLE], 0
    ret

; AH=operation, AL=byte. All registers preserved.
; A failed transfer falls back to UART until resync.
smart_send_word:
    cmp byte [es:SMART_SESSION], SMART_DISPLAY
    jne .skip
    push ax
    push bx
    push cx
    push dx
    push si
    push ds
    push cs
    pop ds
    push ax
    ; A previous INT 16h peek may have left a key in flight. Drain that
    ; response into the ring before overwriting U4. No following poll.
    mov si, 128
.drain:
    cmp byte [es:SMART_PHASE], SMART_READY
    je .ready
    push si
    call smart_keyboard_drain
    pop si
    call runtime_pump
    dec si
    jnz .drain
    pop ax
    jmp short .failed
.ready:
    pop bx
    call smart_word
    jnc .done
.failed:
    call smart_link_failed
.done:
    pop ds
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
.skip:
    ret
