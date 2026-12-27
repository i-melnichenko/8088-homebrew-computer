; The flasher owns the mailbox. A fresh F0/F5 discards any outstanding
; monitor poll. No keyboard, interrupt runtime or ROM services in this image.
%include "smart_link.inc"
%include "video/smart_text.inc"

; Limit slow polls across a whole burst so the foreground can drain
; the 16-byte UART FIFO at 9600 baud even if every reply is delayed.
smart_budget: dw 0
video_menu_ready:
    mov word [smart_budget], 256
    cmp ax, ax                      ; ZF=ready, no competing keyboard polls
    ret

; AL=request, AH=expected reply. Allow the old keyboard latch to settle
; before checking F0h/F5h. Normal video words use alternating reply tags.
smart_exchange:
    out SMART_IO_PORT, al
    mov cx, 64
.settle:
    loop .settle
    call video_menu_ready
smart_exchange_wait:
    mov cx, [smart_budget]
.wait:
    in al, SMART_IO_PORT
    cmp al, ah
    jne .again
    in al, SMART_IO_PORT
    cmp al, ah
    je .done
.again:
    loop .wait
    stc
.done:
    mov [smart_budget], cx
    ret

; AH=operation, AL=byte. Preserve all registers. Abandon the rest of the
; burst after the first timeout, including a failed hold or present.
smart_send_word:
    cmp byte [es:VIDEO_ACTIVE], 0
    je .skip
    push ax
    push bx
    push cx
    mov bx, ax
    call smart_word
    jnc .done
    mov byte [es:VIDEO_ACTIVE], 0
.done:
    pop cx
    pop bx
    pop ax
.skip:
    ret
