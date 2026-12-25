; Smart IO graphics. ES=BIOS state, BP=API frame, DS=ROM (palette uses DS=0).
; Finish through api_board_ok/api_error to keep the burst path stack bounded.
tft_graphics_timeout:
    call smart_link_failed
    jmp api_error

video_palette:
    or al, 0C0h
    jmp tft_graphics_control

video_pixel:
    mov bl, cl
    and bl, 3
    shl bl, 1
    shl bl, 1
    and al, 83h
    test al, 80h
    jz .normal
    xor al, 90h
.normal:
    or bl, al
    or bl, 60h
    mov ax, dx
    shr ax, 1
    mov dx, 80
    jnc .even
    add cx, 8000h
.even:
    mul dx
    shr cx, 1
    shr cx, 1
    add ax, cx
    mov dx, ax
    call tft_graphics_address
    mov al, bl
tft_graphics_control:
    mov ah, SMART_CONTROL
    call smart_send_word
    cmp byte [es:VIDEO_GRAPHICS], 0
    je api_error
    jmp api_board_ok

; DX=14-bit CGA byte offset. The first word drains keyboard ownership.
tft_graphics_address:
    mov al, dh
    mov ah, SMART_CONTROL
    or al, 80h
    call smart_send_word
    mov ah, TFT_ATTR
    mov al, dl
    jmp smart_send_word

video_span:
    cmp byte [es:VIDEO_GRAPHICS], 13h
    je tft_vga_burst
    call tft_graphics_address
    cmp byte [es:VIDEO_GRAPHICS], 0
    je api_error
    inc di
    ; Once drained, no other foreground operation can use C0h until
    ; return. Avoid saving/restoring the whole context for every byte.
.next:
    push ds
    mov ds, [ss:bp-14]
    lodsb
    pop ds
    mov bl, al
    mov cl, 4
    shr al, cl
    or al, TFT_LITERAL
    mov ah, 7Fh
    call smart_fast_exchange
    jc tft_graphics_timeout
    mov al, bl
    and al, 0Fh
    or al, 90h
    mov ah, 0D5h
    call smart_fast_exchange
    jc tft_graphics_timeout
    dec di
    jnz .next
    call runtime_pump
    jmp api_board_ok

; Mode 13h only. Same validated DS:SI and DX as the CGA span, DI=count-1.
; No outstanding poll may share C0h with a packet. Keep the common case
; (consecutive graphics calls) free of further INTs or keyboard traffic.
tft_vga_burst:
    cmp byte [es:SMART_PHASE], SMART_READY
    je .ready
    call smart_park
    cmp byte [es:SMART_PHASE], SMART_READY
    jne api_error
.ready:
    mov bx, dx
    mov al, bh
    mov cl, 4
    shr al, cl
    or al, 0B0h                    ; address bits 15..12
    mov ah, 7Fh
    call smart_fast_exchange
    jc tft_graphics_timeout
    mov ax, bx
    mov cl, 5
    shr ax, cl
    and al, 7Fh                    ; bits 11..5
    mov ah, 70h
    call smart_fast_exchange
    jc tft_graphics_timeout
    mov al, bl
    and al, 1Fh
    or al, 0C0h                    ; bits 4..0, echoed like all payloads
    mov ah, al
    call smart_fast_exchange
    jc tft_graphics_timeout

    push ds
    push es
    mov ds, [ss:bp-14]
    push ds
    pop es
    mov bx, si
    add bx, di
    inc bx                         ; exclusive end (may wrap)
.next:
    lodsb
    cmp al, 0C0h
    jae .extended
    cmp al, ah                     ; U4 cannot signal two identical OUTs
    je .run
.send:
    ; Inline the echo wait. While DS and ES point to the source we
    ; must not fall through to the normal host service slow path.
%macro VGA_ECHO 0
    mov ah, al
    out SMART_IO_PORT, al
    mov cx, 4000h
%%poll:
    in al, SMART_IO_PORT
    cmp al, ah
    jne %%retry
    in al, SMART_IO_PORT
    cmp al, ah
    je %%acked
%%retry:
    loop %%poll
    jmp short .timeout
%%acked:
%endmacro
    VGA_ECHO
    cmp si, bx
    jne .next
    pop es
    pop ds
    mov ax, 0EFEFh                 ; commit, restore keyboard tag 60h
    call smart_fast_exchange
    jc tft_graphics_timeout
    cmp byte [es:API_HOST_MODE], 0
    je api_board_ok
    call runtime_pump
    jmp api_board_ok
.run:
    ; One repeated index was already loaded. Read at most 30 more.
    mov di, si
    mov cx, bx
    sub cx, si
    jz .count
    cmp cx, 30
    jbe .scan
    mov cx, 30
.scan:
    repe scasb
    je .count
    dec di
.count:
    mov ax, di
    sub ax, si
    mov si, di
    or al, 0C0h                    ; C0..DE = 1..31 additional copies
    jmp short .send
.extended:
    ; C0..FF colors use disjoint tags E0..E3 then D0..DF.
    mov dl, al
    mov cl, 4
    shr al, cl
    add al, 0D4h
    VGA_ECHO
    mov al, dl
    and al, 0Fh
    or al, 0D0h
    jmp .send
.timeout:
    pop es
    pop ds
    jmp tft_graphics_timeout
%unmacro VGA_ECHO 0
