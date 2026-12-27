; Smart IO Rev 1 debugger. ES=BIOS state, DS=ROM. The ESP32 owns
; the saved guest page, debugger view and a separate keyboard queue.
SMART_DEBUG   equ 4Ah
TFT_DBG_BEGIN equ 0DBFBh             ; AH=reply, AL=request
TFT_DBG_DRAW  equ 0DAFAh
TFT_DBG_END   equ 0DDFDh

%if DBG_END - DBG_DATA != 133
    %error Smart IO debugger frame size changed
%endif

; Only the OS enables F12 on the display link.
debug_driver_arm:
    cmp byte [es:OS_RUNNING], 1
    jne .done
    mov ax, (SMART_CONTROL << 8) | SMART_DEBUG
    call smart_send_word
.done:
    ret

; Called with interrupts disabled on the guest stack. No bus access.
debug_driver_available:
    cmp byte [es:SMART_SESSION], SMART_DISPLAY
    ret

; Park U8 on D5h so a stale tagged '[' (DBh) cannot acknowledge FBh.
debug_driver_begin:
    call smart_park
    cmp byte [es:SMART_PHASE], SMART_READY
    je .done
    stc
.done:
    ret

; Each high/low nibble is individually acknowledged. FB starts a new
; frame, FA commits the complete buffer, FD restores the guest page.
debug_driver_draw:
    mov ax, TFT_DBG_BEGIN
    call smart_fast_exchange
    jc .done
    mov si, DBG_DATA
.next:
    mov bl, [es:si]
    mov al, bl
    mov cl, 4
    shr al, cl
    or al, 20h
    call .send
    jc .done
    mov al, bl
    and al, 0Fh
    or al, 30h
    call .send
    jc .done
    inc si
    test si, 0Fh
    jnz .skip
    call runtime_pump
.skip:
    cmp si, DBG_END
    jb .next
    mov bl, SMART_POLL               ; first key after FAh uses tag zero
    mov ax, TFT_DBG_DRAW
    jmp smart_fast_exchange
.send:
    mov ah, al
    add ah, 90h
    jmp smart_fast_exchange
.done:
    ret

; BL=60h/61h. Status and command keys are private to the overlay.
debug_driver_key:
    mov al, bl
    out SMART_IO_PORT, al
    mov dx, 95
.retry:
    mov cx, 128
.delay:
    loop .delay
    in al, SMART_IO_PORT
    mov ah, al
    in al, SMART_IO_PORT
    cmp al, ah
    jne .again
    rol ah, 1
    xor ah, bl
    test ah, 1
    jnz .again
    and al, 7Fh
    cmp al, 7Fh
    jne .ok
.again:
    test dl, 3
    jnz .loop
    call runtime_pump
.loop:
    dec dx
    jnz .retry
    stc
    ret
.ok:
    xor bl, 1
    cmp al, 4                        ; 00..04 are statuses, not commands
    ja .return
    cmp al, 1                        ; disconnected or unsupported
    je .resume
    cmp al, 3
    je .resume
    xor al, al
    ret
.resume:
    mov al, DBG_RESUME
.return:
    clc
    ret

; The display can keep the overlay up until INT 1 sends the next frame.
debug_driver_step:
    clc
    ret

debug_driver_resume:
    mov ax, TFT_DBG_END
    call smart_fast_exchange
    jc .done
    mov byte [es:SMART_PHASE], SMART_READY
    mov byte [es:SMART_SETTLE], 0
.done:
    ret

debug_driver_abort:
    call smart_link_failed
    mov al, SMART_HELLO               ; best-effort cancel and restore page
    out SMART_IO_PORT, al
    ret

debug_driver_reset:
    mov ax, TFT_DBG_END
    call smart_fast_exchange
    mov ax, 4B00h | SMART_HELLO       ; disarm NMI before restarting POST
    call smart_exchange
    cli
    mov al, SMART_END
    out SMART_IO_PORT, al
    ret
