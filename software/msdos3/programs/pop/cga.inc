; The CGA mode of the game, part of smart.asm. The game draws with its original
; CGA driver, two bits per pixel, in a RAM copy of the screen with 200 rows of
; 80 bytes one after another. Rectangles of it go to the display in BIOS mode 4.
; This code takes the place of the sound drivers, like the cache in VGA mode. It
; must leave out the words that DOS relocates there.
cga_size equ 200 * 80
cga_buffer equ cga_size             ; for copies with masks, after the screen
cga_room equ 2560
cga_words equ (cga_buffer + cga_room + 15) / 16
cga_screen equ 0F1A7h - driver_segment ; segment in the CGA driver descriptor

cga_allocate:
    mov word [cs:video-lib], 401h   ; and the BIOS mode
    mov ah, 48h
    mov bx, cga_words
    int 21h
    jnc .reserved
    jmp near no_memory
.reserved:
    mov [cs:cga_screen], ax
    mov word [cs:cga_screen-2], 0
    jmp near lib+0E52h

cga_start:                          ; was mov ax, 4 / int 10h
    mov ax, 4
    int 10h
    jnc .ready
    mov dx, video_error-lib
    jmp near fail
.ready:
    push es
    push di
    mov es, [cs:cga_screen]
    xor di, di
    xor ax, ax
    mov cx, cga_size / 2
    cld
    rep stosw
    pop di
    pop es
    ret

; The held keys in BL include Shift only in mode 13h. AH=2 also collects all
; waiting keys, so that one look at them is enough. Without a link the BIOS
; needs all looks in CX to find the module again.
cga_action:
    mov ah, 2
    int 16h
    test al, 3
    jz .done
    or bl, 16
.done:
    cmp byte [cs:lost-lib], 0
    jne .lost
    mov cx, 1
.lost:
    ret

; Copy from port to port. Frame of the driver: [bp-20h] rows, [bp-2] whole bytes
; per row less one, [bp-0Eh] and [bp-16h] first row in the destination and the
; source, [bp-0Ch] and [bp-14h] offset of the first byte in row 0. Nearly all
; copies move whole bytes. Give those the frame of copy_rows.
cga_copy:                           ; was mov cx, [bp-1Ch] / mov bx, [bp+6]
    mov ax, [bp-20h]
    mov [cs:rows-lib], ax
    cmp byte [bp-1Bh], 0            ; shift between the pixels of both
    jne .original
    test byte [bp+6], 7
    jnz .original
    cmp word [bp-24h], 0
    jl .original                    ; bottom to top
    cmp word [bp-1Ah], 29E5h
    jne .original                   ; right to left
    mov cx, [bp-2]
    inc cx
    cmp word [bp-18h], -1           ; masks of the first and the last byte
    je .whole
    mov dx, es
    cmp dx, [cs:cga_screen]
    jne .original
    mul cx
    test dx, dx
    jnz .original
    cmp ax, cga_room
    jbe .whole
.original:
    mov cx, [bp-1Ch]
    mov bx, [bp+6]
    jmp near $$+header+0F390h
.whole:
    mov si, [bp-16h]
    shl si, 1
    add si, [bp-22h]
    mov si, [ss:si]
    add si, [bp-14h]
    mov di, [bp-0Eh]
    shl di, 1
    add di, [bp-6]
    mov di, [ss:di]
    add di, [bp-0Ch]
    mov bx, [bp+12h]
    mov ax, [ss:bx+0Ch]
    mov [bp-4], ax
    mov bx, [bp+10h]
    mov ax, [ss:bx+0Ch]
    mov [bp-1Ch], ax
    mov [bp-1Ah], si
    mov [bp-16h], cx
    mov [bp-2], di
    mov ax, [bp-20h]
    xchg ax, [bp-18h]
    cmp ax, -1
    je .merged

; Some of the pixels in the outer bytes stay. Make whole bytes in the buffer.
    push ax
    push di
    mov bx, cx
    mov cx, [bp-18h]
    mov ax, [bp-1Ch]
    sub ax, bx
    xor dx, dx
    mov di, cga_buffer
    call move_rows
    push es
    pop ds
    mov bx, [bp-16h]
    mov [bp-1Ch], bx
    mov si, cga_buffer
    mov [bp-1Ah], si
    pop di
    pop dx
    mov ah, dl
    call merge_column
    mov si, cga_buffer - 1
    mov di, [bp-2]
    dec di
    add si, bx
    add di, bx
    mov ah, dh
    call merge_column
.merged:
    mov ax, es
    cmp ax, [cs:cga_screen]
    jne .copy
    ; Whole rows only. To compare the columns at the sides would take longer
    ; than to send them.
    call trim_rows
    jz .done
.copy:
    mov bx, [bp-16h]
    mov ax, [bp-1Ch]
    sub ax, bx
    mov dx, [bp-4]
    sub dx, bx
    mov di, [bp-2]
    mov si, [bp-1Ah]
    mov cx, [bp-18h]
    call move_rows
    mov ax, es
    cmp ax, [cs:cga_screen]
    jne .done
    mov bx, [bp-18h]
    mov cx, [bp-16h]
    mov si, [bp-2]
    call cga_present
.done:
    push ss
    pop ds
    jmp near $$+header+0F2BCh

; Take the pixels outside of the mask AH from DI. BX is the distance of rows
; at SI. DS and ES are the segment of the screen.
merge_column:
    cmp ah, -1
    je .done
    mov cx, [bp-18h]
.row:
    mov al, [si]
    xor al, [di]
    and al, ah
    xor al, [di]
    mov [si], al
    add si, bx
    add di, 80
    loop .row
.done:
    ret

; The original loops stay for all other cases. Send what they have drawn.
cga_copy_end:
    pushf
    pop cx
    cld
    push ss
    pop ds
    mov si, [bp-0Ch]
    test ch, 4                      ; DF: from right to left
    jz .right
    sub si, [bp-2]
.right:
    mov ax, [bp-0Eh]                ; last row handled
    mov bx, [cs:rows-lib]
    cmp word [bp-24h], 0
    jl .up
    sub ax, bx
    inc ax
.up:
    call cga_done
    jmp near $$+header+0F2BCh
cga_mask_start:
    mov si, [bp-22h]
    mov [cs:rows-lib], si
    lds si, [bp+0Eh]
    ret
cga_mask_end:
    push ss
    pop ds
    mov ax, [bp-6]
    mov bx, [cs:rows-lib]
    sub ax, bx
    mov si, [bp-0Eh]
    call cga_done
    jmp near $$+header+0F954h
cga_fill_start:
    mov [cs:rows-lib], si
    shl di, 1
    mov dx, [cs:di+3043h]
    ret
cga_fill_end:
    mov ax, [bp-12h]
    mov bx, [cs:rows-lib]
    sub ax, bx
    mov si, [bp-8]
    cmp byte [bp-3], 0FFh
    je .narrow
    inc word [bp-2]
.narrow:
    call cga_done
    jmp near $$+header+0FB7Fh
; Draw an image. Frame: [bp-18h] rows, [bp-2] whole bytes per row less one,
; [bp-6] first row, [bp-0Ah] offset of the first byte in row 0, [bp-10h] source,
; [bp-12h] its bytes per row. Tiles are whole bytes.
cga_image:                          ; was mov cx, [bp-14h] / mov bx, [bp+6]
    mov ax, [bp-18h]
    mov [cs:rows-lib], ax
    cmp byte [bp-13h], 0
    jne .original
    mov bx, [ss:3124h]
    mov dx, [ss:bx+0Ch]
    mov bx, [bp-2]
    inc bx
    sub dx, bx                      ; between the rows of the screen
    mov cx, [bp+6]
    jcxz .copy
    cmp cx, 2
    je .masked
    cmp cx, 9
    je .masked
.original:
    mov cx, [bp-14h]
    mov bx, [bp+6]
    jmp near $$+header+0FDEBh
.copy:                              ; tiles
    cmp word [bp-0Eh], -1
    jne .original
    call .first
    mov cx, [bp-18h]
    mov ax, [bp-12h]
    sub ax, bx
    call move_rows
    jmp short .sent

; Parts of tiles over others: first their mask, then the image. AH masks the
; pixels in the last byte.
.masked:
    mov ax, [bp-0Eh]
    cmp bx, 1
    je .single
    cmp al, -1
    jne .original
    mov al, ah
.single:
    mov ah, al
    call .first
    mov [bp-16h], dx
    sub [bp-12h], bx
    mov dx, [bp-18h]
    cmp cx, 9
    mov bx, cga_transparent
    je .mask_row
    mov bl, ah
.or_row:
    mov cx, [bp-2]
    shr cx, 1
    jnc .or_pairs
    lodsb
    or [es:di], al
    inc di
.or_pairs:
    jcxz .or_last
.or:
    lodsw
    or [es:di], ax
    inc di
    inc di
    loop .or
.or_last:
    lodsb
    and al, bl
    or [es:di], al
    inc di
    add si, [bp-12h]
    add di, [bp-16h]
    dec dx
    jnz .or_row
    jmp short .sent
.mask_row:
    mov cx, [bp-2]
    jcxz .mask_last
.mask:
    lodsb
    mov bl, al
    mov al, [cs:bx]
    and [es:di], al
    inc di
    loop .mask
.mask_last:
    lodsb
    and al, ah
    mov bl, al
    mov al, [cs:bx]
    and [es:di], al
    inc di
    add si, [bp-12h]
    add di, [bp-16h]
    dec dx
    jnz .mask_row
.sent:
    push ss
    pop ds
    mov ax, [bp-6]
    mov bx, [cs:rows-lib]
    mov si, [bp-0Ah]
    call cga_done
    jmp near $$+header+0FD41h
.first:                             ; first bytes in SI and DI
    mov di, [bp-6]
    shl di, 1
    add di, [bp-0Ch]
    mov di, [ss:di]
    add di, [bp-0Ah]
    mov si, [bp-10h]
    ret
cga_image_end:
    push ss
    pop ds
    mov ax, [bp-6]
    mov bx, [cs:rows-lib]
    sub ax, bx
    mov si, [bp-0Ah]
    call cga_done
    jmp near $$+header+0FD41h

; BX rows from row AX, first byte ES:SI in row 0, [bp-2]+1 bytes wide.
cga_done:
    mov cx, es
    cmp cx, [cs:cga_screen]
    jne .no
    cld
    mov cl, 80
    mul cl
    add si, ax
    mov cx, [bp-2]
    inc cx
    call cga_present
.no:
    ret

; Send BX rows of CX bytes at ES:SI if ES is the display. Clobbers AX, BX, CX,
; DX, SI, DI.
cga_present:
    mov ax, es
    cmp ax, [cs:cga_screen]
    jne .done
    cmp byte [cs:lost-lib], 0
    jne .done
    push ds
    mov ds, ax
    mov dx, si
    mov di, 80
    mov ah, 81h
    int 10h
    pop ds
    jnc .done
    call display_lost
.done:
    ret

; A mirrored image starts with the unused pixels of its last bytes. Shift the
; row on the stack to the left by [bp+8] bits, from its end. Keep BX.
cga_shift:                          ; was mov ah, [bp+8] / cmp ah, 0
    mov cl, [bp+8]
    test cl, cl
    jz .done
    pop di
    push di
    push bx
    mov bx, 1
    shl bx, cl
    dec bx                          ; bits for the word before
    xor dx, dx
    mov si, di
    mov ax, [bp+0Ah]
    add si, ax
    shr ax, 1
    pushf
    mov ch, al
    test al, al
    jz .odd
.word:
    dec si
    dec si
    mov ax, [es:si]
    xchg al, ah
    rol ax, cl
    mov di, ax
    and di, bx
    xor ax, di
    or ax, dx
    mov dx, di
    xchg al, ah
    mov [es:si], ax
    dec ch
    jnz .word
.odd:
    popf
    jnc .even
    dec si
    mov al, [es:si]
    shl al, cl
    or al, dl
    mov [es:si], al
.even:
    pop bx
.done:
    jmp near $$+header+0F097h

cga_send_screen:                    ; see vga_send_screen
    mov es, [cs:cga_screen]
    xor si, si
    mov bx, 200
    mov cx, 80
    jmp near cga_present
%if ($-$$) > header+19043h
    %error CGA code overlaps a relocation
%endif

original_to 19080h                  ; page of lib
cga_transparent equ $ - lib         ; masks of the pixels 0 in a byte
%if cga_transparent & 0FFh
    %error table does not start a page
%endif
%assign I 0
%rep 256
    db ((I & 0C0h) == 0) * 0C0h | ((I & 30h) == 0) * 30h | ((I & 0Ch) == 0) * 0Ch | ((I & 3) == 0) * 3
%assign I I+1
%endrep

; Draw the pixels of an image that are not 0. Frame of the driver: [bp-18h]
; rows, [bp-2] bytes per row less one, [bp-6] first row, [bp-0Ah] offset of the
; first byte in row 0, [bp-10h] source, [bp-12h] its bytes per row, [bp-14h]
; shift to the left into the first byte, [bp-0Eh] masks of the first and the
; last byte. Work on words with the leftmost pixels in the high bits. BP keeps
; the pixels that belong to the next word.
draw_rows: dw 0
draw_words: dw 0                    ; before the last one of a row
draw_last: dw 0                     ; its mask
draw_gap: dw 0                      ; between rows of the source
draw_next: dw 0                     ; and of the screen
draw_shift: db 0                    ; if a row starts within a byte, or 0
cga_draw:                           ; was mov cx, [bp-14h]
    mov ax, [bp-18h]
    mov [cs:rows-lib], ax
    mov [cs:draw_rows-lib], ax
    mov cx, [bp-14h]
    mov si, [bp-10h]
    xor dl, dl
    cmp dl, [bp-8]                  ; twice the pixels to skip in the first byte
    je .shift
    cmp byte [bp-0Eh], -1
    je .within
    jmp near $$+header+0CFC3h
.within:
    cmp cl, [bp-8]
    ja .shift
    mov dl, cl
.shift:
    mov [cs:draw_shift-lib], dl
    mov bx, [bp-2]
    mov ax, [bp-0Eh]                ; AH = last byte
    test bx, bx
    jnz .several
    mov ah, al
.several:
    xor al, al
    test bl, 1
    jz .mask                        ; the last word is only one byte
    mov al, ah
    mov ah, -1
.mask:
    cmp cl, 8
    jne .order
    xchg al, ah
.order:
    mov [cs:draw_last-lib], ax
    mov ax, bx
    shr ax, 1
    mov [cs:draw_words-lib], ax
    inc ax
    shl ax, 1                       ; bytes to draw
    mov di, [ss:3124h]
    mov bx, [ss:di+0Ch]
    sub bx, ax
    mov [cs:draw_next-lib], bx
    mov bx, [bp-12h]
    sub bx, ax
    cmp dl, 1
    sbb ax, ax
    inc ax                          ; and 1 if a row starts within a byte
    sub bx, ax
    mov [cs:draw_gap-lib], bx
    mov di, [bp-6]
    shl di, 1
    add di, [bp-0Ch]
    mov di, [ss:di]
    add di, [bp-0Ah]
    push bp
    mov bx, cga_transparent
    cmp cl, 6
    ja draw_0
    je draw_2
    cmp cl, 4
    jb .6
    jmp near draw_4
.6: jmp near draw_6

%macro draw_word 2                  ; pixels to shift by, 1 for the last word
    lodsw
%if %1 = 0
%if %2
    and ax, [cs:draw_last-lib]
%else
    test ax, ax
%endif
    jz %%empty
    mov bl, al
    mov dl, [cs:bx]
    mov bl, ah
    mov dh, [cs:bx]
%else
%if %1 = 6
    rol ax, 1
    rol ax, 1
%else
    xchg al, ah
%rep %1
    ror ax, 1
%endrep
%endif
    mov dx, ax
    and dx, (0FFFFh << (16 - %1)) & 0FFFFh
    xor ax, dx
    or ax, bp
    mov bp, dx
%if %2
    and ax, [cs:draw_last-lib]
%endif
    jz %%empty
    mov bl, ah
    mov dl, [cs:bx]
    mov bl, al
    mov dh, [cs:bx]
    xchg al, ah
%endif
    and dx, [es:di]
    or ax, dx
    stosw
%if %2
    jmp short %%done
%else
    loop .word
    jmp short %%done
%endif
%%empty:
    inc di
    inc di
%if %2 = 0
    loop .word
%endif
%%done:
%endmacro
%macro draw_image 1
draw_%1:
%if %1
    xor bp, bp
    mov cl, [cs:draw_shift-lib]
    test cl, cl
    jz .words
    lodsb
    mov ah, al
    xor al, al
    shl ax, cl
    mov bp, ax
.words:
%endif
    mov cx, [cs:draw_words-lib]
    jcxz .last
.word:
    draw_word %1, 0
.last:
    draw_word %1, 1
    add si, [cs:draw_gap-lib]
    add di, [cs:draw_next-lib]
    dec word [cs:draw_rows-lib]
%if %1 = 4
    jz .end
    jmp near draw_%1
.end:
%else
    jnz draw_%1
%endif
    jmp near draw_done
%endmacro
    draw_image 0
    draw_image 2
    draw_image 4
    draw_image 6
draw_done:
    pop bp
    mov ax, [bp-6]
    jmp short cga_drawn
cga_draw_end:                       ; [bp-6] is one row past the last
    mov ax, [bp-6]
    sub ax, [cs:rows-lib]
cga_drawn:
    mov bx, [cs:rows-lib]
    mov si, [bp-0Ah]
    call cga_done
    jmp near $$+header+0CF0Ch

%if ($-$$) > header+19592h
    %error CGA code overlaps a relocation
%endif
