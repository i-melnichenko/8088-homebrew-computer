; INT 10h modes 04h and 13h. Smart IO owns the page, with no B800h
; or A000h aperture. AH=80h copies spans from conventional memory.
; ES=BIOS state, BP=API frame. All guest registers preserved.
pc_graphics_start:
    cmp byte [es:SMART_VIDEO], 1
    jne api_error
    cmp byte [es:SMART_OFFLINE], 0
    jne api_error
    ; Drain a pending key first. Old firmware acknowledges unknown controls
    ; with D5h. Only D6h confirms support for the requested 4Ch/4Eh mode.
    mov ax, (TFT_CONTROL << 8) | 49h
    call smart_video_send
    cmp byte [es:SMART_PHASE], SMART_READY
    jne api_error
    mov ax, 7FE4h
    call smart_video_exchange
    jc pc_graphics_timeout
    mov ax, 0D69Ch
    cmp byte [ss:bp-2], 4
    je .start
    mov al, 9Eh
.start:
    call smart_video_exchange
    jc .legacy
    xor ax, ax
    mov ds, ax
    mov al, [ss:bp-2]
    mov [es:SMART_GRAPHICS], al
    mov [0449h], al
    mov bx, 4000h
    cmp al, 4
    je .size
    mov bx, 0FA00h
.size:
    mov [044Ch], bx
    mov word [0450h], 0
    mov byte [0484h], 24
    mov byte [0466h], 20h         ; black, cyan/magenta/white
    jmp api_board_ok
.legacy:
    in al, SMART_IO_PORT
    cmp al, 0D5h
    je api_error
pc_graphics_timeout:
    mov byte [es:SMART_GRAPHICS], 0
    mov byte [es:SMART_OFFLINE], 1
    mov byte [es:SMART_PHASE], SMART_IDLE
    mov byte [es:SMART_SETTLE], 0
    jmp api_error

; INT 16h/AH=80h. Read held BLE arrows and F1 (also Shift in 13h)
; without consuming keys. The 4Dh reply always has bit 7 set.
pc_graphics_keys:
    cmp byte [es:SMART_GRAPHICS], 0
    je api_error
    mov ax, (TFT_CONTROL << 8) | 49h
    call smart_video_send
    cmp byte [es:SMART_GRAPHICS], 0
    je api_error
    mov ax, 7FE4h
    call smart_video_exchange
    jc pc_graphics_timeout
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
    jmp pc_graphics_timeout
.latched:
    and ax, 1Fh
    mov [ss:bp-2], ax
    jmp api_board_ok

pc_graphics_palette:
    cmp byte [es:SMART_GRAPHICS], 4
    jne api_error
    xor ax, ax
    mov ds, ax
    mov al, [0466h]
    test bh, bh
    jz .background
    cmp bh, 1
    jne api_error
    and al, 1Fh
    test bl, 1
    jz .send
    or al, 20h
    jmp short .send
.background:
    and al, 20h
    and bl, 1Fh
    or al, bl
.send:
    mov [0466h], al
    or al, 0C0h
    jmp pc_graphics_control

; AH=0Ch, BH=0, CX=x, DX=y, AL=color with optional XOR bit.
pc_graphics_pixel:
    cmp byte [es:SMART_GRAPHICS], 4
    jne api_error
    test bh, bh
    jnz api_error
    cmp cx, 320
    jae api_error
    cmp dx, 200
    jae api_error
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
    call pc_graphics_address
    mov al, bl
pc_graphics_control:
    mov ah, TFT_CONTROL
    call smart_video_send
    cmp byte [es:SMART_GRAPHICS], 0
    je api_error
    jmp api_board_ok

; DX=14-bit CGA or 16-bit VGA byte offset. The first word drains keyboard ownership.
pc_graphics_address:
    mov al, dh
    mov ah, TFT_TEXT
    cmp byte [es:SMART_GRAPHICS], 13h
    je .high
    mov ah, TFT_CONTROL
    or al, 80h
.high:
    call smart_video_send
    mov ah, TFT_ATTR
    mov al, dl
    jmp smart_video_send

; DS:SI source, CX=1..256 bytes, DX=destination. Check both endpoints
; before touching the latch. A span may end exactly at the segment limit.
pc_graphics_span:
    cmp byte [es:SMART_GRAPHICS], 0
    je api_error
    mov di, cx
    dec di
    cmp di, 255
    ja api_error
    mov ax, dx
    add ax, di
    jc api_error
    mov bx, 4000h
    cmp byte [es:SMART_GRAPHICS], 13h
    jne .limit
    mov bx, 0FD00h                  ; 64000 indices then 256 RGB triplets
.limit:
    cmp ax, bx
    jae api_error
    mov cl, 4
    mov ax, si
    shr ax, cl
    add ax, [ss:bp-14]
    jc api_error
    cmp ax, 50h
    jb api_error
    mov ax, si
    add ax, di
    jc api_error
    shr ax, cl
    add ax, [ss:bp-14]
    jc api_error
    mov bx, es
    sub bx, RAM_SEGMENT - 0800h
    cmp ax, bx
    jae api_error
    call pc_graphics_address
    cmp byte [es:SMART_GRAPHICS], 0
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
    call smart_video_exchange
    jc pc_graphics_timeout
    mov al, bl
    and al, 0Fh
    or al, 90h
    mov ah, 0D5h
    call smart_video_exchange
    jc pc_graphics_timeout
    dec di
    jnz .next
    call runtime_pump
    jmp api_board_ok
