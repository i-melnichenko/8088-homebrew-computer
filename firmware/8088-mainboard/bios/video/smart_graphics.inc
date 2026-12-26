; Smart IO graphics. ES=BIOS state, BP=API frame, DS=ROM (palette uses DS=0).
; Finish through api_board_ok/api_error to keep the burst path stack bounded.
tft_graphics_timeout:
    call smart_link_failed
    jmp api_error

; The words for colors 30h..3Fh start with EFh, the last byte of a rectangle.
; U4 cannot signal the same byte twice, so put another word in between.
video_palette:
    push ax
    call smart_park
    pop ax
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
    call tft_own_mailbox
    jne api_error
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

; ZF=1 once no keyboard poll is outstanding. Preserves all registers.
tft_own_mailbox:
    cmp byte [es:SMART_PHASE], SMART_READY
    je .done
    call smart_park
    cmp byte [es:SMART_PHASE], SMART_READY
.done:
    ret

; Wait up to about 50 ms for the status of a packet, twice in a row.
; CF=1 if the module rejected it or stays silent. Clobbers AX, CX, DL.
rect_status:
    mov dl, 28
.round:
    mov cx, 128
.poll:
    in al, SMART_IO_PORT
    cmp al, TFT_ACCEPTED
    je .confirm
    cmp al, TFT_REJECTED
    je .confirm
.next:
    loop .poll
    call runtime_pump
    dec dl
    jnz .round
    stc
    ret
.confirm:
    mov ah, al
    in al, SMART_IO_PORT
    cmp al, ah
    jne .next
    cmp al, TFT_ACCEPTED
    je .done                        ; CF clear
    stc
.done:
    ret

; Rectangle in either mode, already validated: DS:SI, CX=width, BX=rows,
; DI=distance between source rows, DX=destination. Each packet carries as
; many whole rows as fit in 256 bytes, or one longer row. Only its start
; and its status are acknowledged. The bytes between them follow the CPU
; clock, so no interrupt may touch the bus until the closing EFh.
; A CRC-8 covers the start and the header, so that the module can trust the
; size. A 16-bit sum in BX covers the header and the pixels: destination +
; width + 256 * rows + words. An odd row starts with a single byte.
RECT_WIDTH   equ 18                 ; offsets below the API frame in BP
RECT_LEFT    equ 20                 ; rows still to send
RECT_ROWS    equ 22                 ; whole rows per packet
RECT_COUNT   equ 24                 ; rows in this packet
RECT_GAP     equ 26                 ; source bytes between rows
RECT_DEST    equ 28
RECT_SOURCE  equ 30
RECT_TRIES   equ 32
RECT_BLOCKS  equ 34                 ; passes of the unrolled loop per row
RECT_ENTRY   equ 36                 ; start of a row
RECT_PAIRS   equ 38                 ; first word of a row
RECT_PITCH   equ 40                 ; bytes per scan line
RECT_LOCALS  equ 24
RECT_RETRIES equ 4
video_rect:
    call tft_own_mailbox
    jne api_error
    sub sp, RECT_LOCALS
    mov [ss:bp-RECT_WIDTH], cx
    mov [ss:bp-RECT_LEFT], bx
    mov [ss:bp-RECT_DEST], dx
    mov [ss:bp-RECT_SOURCE], si
    sub di, cx
    mov [ss:bp-RECT_GAP], di
    call pc_graphics_pitch
    mov [ss:bp-RECT_PITCH], ax
    mov ax, 256
    xor dx, dx
    div cx
    cmp ax, 1
    adc ax, 0
    mov [ss:bp-RECT_ROWS], ax
    ; Enter the unrolled loop in the middle for the odd words of a row.
    mov di, cx
    shr di, 1
    mov ax, di
    and al, 15
    mov cl, .block_word
    mul cl
    mov bx, .tail
    sub bx, ax
    mov [ss:bp-RECT_PAIRS], bx
    test byte [ss:bp-RECT_WIDTH], 1
    jz .even
    mov bx, .odd
.even:
    mov [ss:bp-RECT_ENTRY], bx
    mov cl, 4
    shr di, cl
    inc di
    mov [ss:bp-RECT_BLOCKS], di
.packet:
    mov byte [ss:bp-RECT_TRIES], RECT_RETRIES
    mov ax, [ss:bp-RECT_ROWS]
    cmp ax, [ss:bp-RECT_LEFT]
    jbe .count
    mov ax, [ss:bp-RECT_LEFT]
.count:
    mov [ss:bp-RECT_COUNT], ax
.retry:
    ; U4 cannot signal the same byte twice. Alternate bit 1 on a retry.
    mov al, [ss:bp-RECT_TRIES]
    and al, 1
    shl al, 1
    or al, [ss:bp-RECT_WIDTH+1]     ; bit 8 of the width
    or al, TFT_RECT
    mov ah, 7Fh
    mov di, ax
    call smart_fast_exchange
    jc .rejected
    mov si, [ss:bp-RECT_SOURCE]
    mov dx, [ss:bp-RECT_DEST]
    mov cl, [ss:bp-RECT_WIDTH]
    mov ch, [ss:bp-RECT_COUNT]
    mov ax, di
    mov bx, rect_crc
    xlatb
    xor al, dh
    xlatb
    xor al, dl
    xlatb
    xor al, cl
    xlatb
    xor al, ch
    xlatb
    mov di, ax                      ; CRC, AH is still 7Fh
    mov ds, [ss:bp-14]
    mov bx, dx
    add bx, [bp-RECT_WIDTH]
    add bh, ch
    pushf
    cli
    in al, SMART_IO_PORT            ; an IRQ may have outlasted the receiver
    cmp al, ah
    jne .sent
    mov al, dh
    out SMART_IO_PORT, al
    mov al, dl
    out SMART_IO_PORT, al
    mov al, cl
    out SMART_IO_PORT, al
    mov al, ch
    out SMART_IO_PORT, al
    mov ax, di
    out SMART_IO_PORT, al
    mov al, ch
    xor ah, ah
    mov di, ax                      ; rows
    mov dx, SMART_IO_PORT
.row:
    mov cx, [bp-RECT_BLOCKS]
    jmp [bp-RECT_ENTRY]
.odd:
    lodsb
    xor ah, ah
    add bx, ax
    out dx, al
    jmp [bp-RECT_PAIRS]
.block:
%rep 16
    lodsw
    add bx, ax
    out dx, al
    mov al, ah
    out dx, al
%endrep
.tail:
.block_word equ (.tail - .block) / 16
    loop .block
    add si, [bp-RECT_GAP]
    dec di
    jnz .row
    mov al, bl
    out dx, al
    mov al, bh
    out dx, al
    mov al, TFT_COMMIT
    out dx, al
.sent:
    popf
    push cs
    pop ds
    call rect_status
    jc .rejected
    mov [ss:bp-RECT_SOURCE], si
    mov cx, [ss:bp-RECT_COUNT]
    mov ax, [ss:bp-RECT_PITCH]
    mul cx
    add [ss:bp-RECT_DEST], ax
    sub [ss:bp-RECT_LEFT], cx
    jnz .packet
    add sp, RECT_LOCALS
    cmp byte [es:API_HOST_MODE], 0
    je api_board_ok
    call runtime_pump
    jmp api_board_ok
.rejected:
    in al, SMART_IO_PORT
    cmp al, TFT_REJECTED
    jne .failed
    dec byte [ss:bp-RECT_TRIES]
    jnz .retry
.failed:
    add sp, RECT_LOCALS
    jmp tft_graphics_timeout

rect_crc:                           ; polynomial 07h, from zero
%assign CRC_INDEX 0
%rep 256
    %assign CRC_VALUE CRC_INDEX
    %rep 8
        %assign CRC_VALUE ((CRC_VALUE << 1) ^ ((CRC_VALUE >> 7) * 107h)) & 0FFh
    %endrep
    db CRC_VALUE
    %assign CRC_INDEX CRC_INDEX + 1
%endrep
%undef CRC_INDEX
%undef CRC_VALUE
