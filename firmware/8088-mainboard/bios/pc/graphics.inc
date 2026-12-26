; INT 10h graphics policy, BDA and caller validation. ES=BIOS state.
; Hand the driver a six-bit palette value in AL, a checked CX/DX pixel
; with color/XOR in AL, or a span at DX with saved DS:SI and DI=count-1.
pc_graphics_start:
    cmp byte [es:VIDEO_ACTIVE], 0
    je api_error
    call video_driver_mode
    jc api_error
    xor ax, ax
    mov ds, ax
    call pc_text_clear             ; the page that follows a lost session
    mov al, [ss:bp-2]
    mov [es:VIDEO_GRAPHICS], al
    mov [0449h], al
    mov word [044Ah], 40           ; graphics has 40 text cells per row
    mov bx, 4000h
    cmp al, 4
    je .size
    mov bx, 0FA00h
.size:
    mov [044Ch], bx
    mov word [0450h], 0
    mov word [0460h], 0607h
    mov byte [0484h], 24
    mov byte [0466h], 30h         ; black, bright cyan/magenta/white
    jmp api_board_ok

; AH=0Bh. Text modes have no border to color but keep the value for the BDA.
pc_graphics_palette:
    cmp byte [es:VIDEO_GRAPHICS], 13h
    je api_error
    xor ax, ax
    mov ds, ax
    mov al, [0466h]
    test bh, bh
    jz .background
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
    cmp byte [es:VIDEO_GRAPHICS], 0
    jne video_palette
    jmp api_return

; AH=0Ch, CX=x, DX=y, AL=color with optional XOR bit.
pc_graphics_pixel:
    cmp byte [es:VIDEO_GRAPHICS], 4
    jne api_error
    cmp cx, 320
    jae api_error
    cmp dx, 200
    jae api_error
    jmp video_pixel

; DS:SI source, CX=1..256 bytes, DX=destination. Check both endpoints
; before touching the latch. A span may end exactly at the segment limit.
pc_graphics_span:
    cmp byte [es:VIDEO_GRAPHICS], 0
    je api_error
    mov di, cx
    dec di
    cmp di, 255
    ja api_error
    mov ax, dx
    add ax, di
    jc api_error
    mov bx, 4000h
    cmp byte [es:VIDEO_GRAPHICS], 13h
    jne .limit
    mov bx, 0FD00h                  ; 64000 indices then 256 RGB triplets
.limit:
    cmp ax, bx
    jae api_error
    mov ax, si
    add ax, di
    jc api_error
    call pc_graphics_source
    jc api_error
    jmp video_span

; Rectangle: DS:SI source, CX=bytes per row, BX=1..200 rows, DI=distance
; between source rows, DX=destination of the first row. Destination rows are
; 320 bytes apart in mode 13h and end at or before FD00h. Mode 4 has 80 bytes
; and 3E80h. It numbers the scan lines from the top, without the interlace.
pc_graphics_rect:
    cmp byte [es:VIDEO_GRAPHICS], 0
    je api_error
    test cx, cx
    jz api_error
    call pc_graphics_pitch
    cmp cx, ax
    ja api_error
    dec bx                          ; last row
    cmp bx, 200
    jae api_error
    push dx
    mul bx                          ; at most 63680
    pop dx
    add ax, dx
    jc api_error
    add ax, cx
    jc api_error
    cmp byte [es:VIDEO_GRAPHICS], 4
    jne .limit
    cmp ax, 80*200
    ja api_error
.limit:
    cmp ax, 0FD00h
    ja api_error
    push dx
    mov ax, di
    mul bx
    test dx, dx
    pop dx
    jnz api_error
    add ax, si
    jc api_error
    add ax, cx                      ; exclusive end, 0000h is the limit
    jnc .end
    jnz api_error
.end:
    dec ax
    inc bx
    push bx
    push cx
    call pc_graphics_source
    pop cx
    pop bx
    jc api_error
    jmp video_rect

; AX=bytes per scan line of the graphics page.
pc_graphics_pitch:
    mov ax, 320
    cmp byte [es:VIDEO_GRAPHICS], 4
    jne .done
    mov ax, 80
.done:
    ret

; SI=first and AX=last offset in the caller's DS. CF=1 unless both lie in
; conventional RAM between the BDA and BIOS state. Clobbers AX, BX, CL.
pc_graphics_source:
    mov cl, 4
    shr ax, cl
    add ax, [ss:bp-14]
    jc .done
    mov bx, es
    sub bx, RAM_SEGMENT - 0800h
    cmp ax, bx
    cmc
    jc .done
    mov ax, si
    shr ax, cl
    add ax, [ss:bp-14]
    jc .done
    cmp ax, 50h
.done:
    ret
