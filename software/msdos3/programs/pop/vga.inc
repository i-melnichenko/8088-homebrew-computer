; The VGA mode of the game, part of smart.asm. A RAM copy of the mode 13h screen
; takes the place of the memory at A000h. The code uses the room of two video
; drivers, the data that of the sound drivers and free memory of DOS.
screen equ 5DE2h                ; segment in the VGA driver descriptor
page_size equ dac + 768
; What the game needs after allocate: 24 KiB that it takes before it checks the
; rest, 256 KiB for that check, which asks for 255, and the headers of DOS.
game_memory equ (24 + 256) * 1024 + 2 * 16
; The unpacker and the start of the cache take the place of the sound drivers in
; the load module. Without sound nothing uses them.
sound_drivers equ 17CC8h
sound_drivers_end equ 1AD9Eh
unpacker equ (sound_drivers + 15) & ~15
gap_header equ (sound_drivers_end & ~15) - 16
cache_entries equ 128
gap equ 2 * cache_entries       ; in place of an entry
prince_images equ 4538h         ; near pointer to a count and far pointers
prince_color equ 4E5Eh          ; near pointer to the word with his colors
; The first part of that block helps to unpack: a table of pixel pairs,
; 1 KiB of zeros and the unpacked data. The history of the packed format
; is a ring, so its position 3BEh has to match the start of the data.
pairs equ 0
unpacked equ 07BEh
unpacked_max equ 1536
scratch_size equ 3584
; Variables of convert. A copy past the end of the unpacked data may reach them,
; so they are set afterwards.
rows_left equ scratch_size - 2
row_step equ scratch_size - 4   ; to the next row of the unpacked data
pairs_size equ scratch_size - 6 ; pixels per row, rounded up
distance equ scratch_size - 8   ; from the last run to the end of the row
run_start equ scratch_size - 10
room_left equ scratch_size - 12 ; end of the room for runs
; The longest run of pixels that the unrolled loops copy at once. Wider images
; than new_row are not kept, so that a larger distance leads to another row.
run_pairs equ 16
new_row equ 160
transparent equ 10h             ; the drawing mode that leaves out pixels of color 0
swap_words equ 8
; Images with transparent pixels, as the runs of pixels to copy. The prince's
; are found by their packed source, which stays at one address while a level is
; loaded. A checksum catches a replaced one. All others are found by the image
; that the game keeps in its heap. The cache consists of adjacent blocks. The
; free room moves through it and replaces what has not been found since its last
; visit. An entry without a segment is free. One block is never free: it covers
; all memory between the two parts of the cache.
; A block of the cache: height and width of the image at 0 and 2, then
block_entry equ 4               ; 0 for unused room as well
block_size equ 6                ; paragraphs
block_found equ 8               ; not 0 if found since the last visit
runs equ 9
%if (unpacked & 3FFh) != 3BEh || unpacked - 1024 < 512 || unpacked + unpacked_max + 66 > scratch_size
    %error scratch layout
%endif
%if gap != 100h
    %error new_entry tests only the high byte
%endif

vga_allocate:
    mov ah, 48h
    mov bx, page_size / 16
    int 21h
    jc no_memory
    push ds
    push cs
    pop ds
    mov [screen], ax
    mov ax, cs
    add ax, (unpacker - driver_segment) / 16
    mov [scratch-lib], ax
    add ax, scratch_size / 16
    mov [cache_start-lib], ax
    mov [cache_next-lib], ax
    add ax, (gap_header - unpacker - scratch_size) / 16
    mov [free_end-lib], ax
    mov [cache_end-lib], ax
    mov es, ax
    ; The cache also gets all that the game does not need.
    mov ah, 48h
    mov bx, -1
    int 21h                         ; BX = size of the largest block
    sub bx, game_memory / 16
    jbe .reserved
    mov ah, 48h
    int 21h
    jc .reserved
    mov cx, ax
    sub cx, [cache_end-lib]
    mov word [es:block_entry], gap
    mov [es:block_size], cx
    mov es, ax                      ; one free block
    mov word [es:block_entry], 0
    mov [es:block_size], bx
    add ax, bx
    mov [cache_end-lib], ax
.reserved:
    mov es, [scratch-lib]
    pop ds
    cld
    xor di, di
    xor ax, ax
    mov cx, scratch_size / 2
    rep stosw
    ; Pixels of a packed byte, F0h added to all but zero. ANDing with the
    ; color row (0Fh, 1Fh..FFh) then gives their final values.
    xor di, di
    xor bx, bx
.pair:
    mov al, bl
    mov cl, 4
    shr al, cl
    mov ah, bl
    and ah, 0Fh
    jz .high
    or ah, 0F0h
.high:
    test al, al
    jz .store
    or al, 0F0h
.store:
    stosw
    inc bl
    jnz .pair
    jmp near lib+0E52h

; The blits below keep their row loops. Trap them once at the start for
; the row count and once at the end to send the whole rectangle when it
; went to the real display. Offscreen compositing stays in the CPU.
mask_start:
    mov [bp-12h], ax
    mov [cs:rows-lib], ax
    ret
sprite_start:
    mov [bp-10h], ax
    mov [cs:rows-lib], ax
    ret
fill_start:
    mov [bp-2], ax
    mov [cs:rows-lib], si
    ret

; Plain copies keep the row state in registers. AX and DX are the gaps
; between rows of the source and the destination.
copy_rows:                          ; was mov bx, 5F77h for mode 0
    mov bx, 5F77h
    pushf
    pop ax
    test ax, 400h
    jnz .original
    mov dx, [bp-4]
    test dx, dx
    js .original
    mov ax, es
    cmp ax, [cs:screen]
    jne .copy
    call trim_rows
    jnz .changed
    jmp near copy_end.done
.changed:
    call trim_sides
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
    mov bx, [bp-18h]
    mov cx, [bp-16h]
    mov si, [bp-2]
    jmp near copy_end.send
.original:
    jmp near lib+5F5Eh
blit_rows:                          ; was mov bx, 6459h for mode 0
    mov bx, [bp-0Eh]
    mov ax, [bp-0Ch]
    sub ax, bx
    mov dx, [bp-8]
    sub dx, bx
    mov di, [bp-6]
    mov si, [bp-0Ah]
    xor cx, cx
    xchg cx, [cs:rows-lib]
    call move_rows
    mov bx, [bp-10h]
.send:
    mov cx, [bp-0Eh]
    mov si, [bp-6]
    call present
    pop ds
    les ax, [bp+0Ch]
    jmp near lib+63F3h

; Images over the prince, such as a pillar. OR the runs of an image, unrolled
; like the other loops. DI is the end of the run then.
%assign offset -2 * run_pairs
or_pairs:
%rep run_pairs
    lodsw
    or [es:byte di+offset], ax
%assign offset offset + 2
%endrep
or_runs:
    lodsw
    add di, ax
    lodsw
    sub ax, even_run - lib
    jle .even
    sub ax, odd_run - even_run
    jg .done
    mov cx, ax
    lodsb
    or [es:di], al
    inc di
    mov ax, cx
.even:                              ; AX is minus the number of pairs
    sub di, ax
    sub di, ax
    mov cx, ax
    shl ax, 1
    shl ax, 1
    add ax, cx
    add ax, or_runs - lib
    jmp ax
.done:
    jmp near or_rows.sent
%if or_runs - or_pairs != 5 * run_pairs
    %error OR loop
%endif

or_rows:                            ; was the loop at 1311Dh for mode 2
    test dl, dl
    jnz .inverted
    mov si, [bp+0Ch]                ; DS:SI=image
    call runs_of
    jc .pixels
    cmp word [cs:bx+c_sum], 0
    jne .pixels
    mov ds, [cs:bx+c_data]
    mov si, runs
    jmp short or_runs
.pixels:                            ; clipped. Leave out empty pairs
    mov si, [bp-0Ah]
    mov bx, [bp-0Eh]
    mov dx, [bp-8]
    sub dx, bx
.row:
    mov cx, bx
    shr cx, 1
    jnc .pairs
    lodsb
    or [es:di], al
    inc di
.pairs:
    jcxz .end
.pair:
    lodsw
    test ax, ax
    jz .empty
    or [es:di], ax
.empty:
    inc di
    inc di
    loop .pair
.end:
    add si, [bp-0Ch]
    sub si, bx
    add di, dx
    dec word [bp-10h]
    jnz .row
.sent:
    xor bx, bx
    xchg bx, [cs:rows-lib]
    jmp near blit_rows.send
.inverted:                          ; mode 6, one row
    lodsb
    xor al, dl
    or [es:di], al
    inc di
    loop .inverted
    jmp near lib+6460h

; Take columns without a change off both sides, four pixels at a time. A row
; of such a strip takes about 100 clocks to compare and saves 150 in the copy
; and the transfer. The middle row comes first because it usually shows a
; change at once. Small areas are not worth the preparation.
; The clipping is over, so its variables are free: [bp-0Ah] and [bp-0Ch] hold
; the offset of the middle row in the source and the destination, [bp-0Eh]
; and [bp-10h] the passes and the entry of the unrolled loop.
strip equ 4                         ; pixels
trim_sides:
    cmp word [bp-16h], 4 * strip
    jb .done
    mov ax, [bp-18h]
    cmp ax, 6
    jb .done
    mov bx, ax
    shr ax, 1
    call row_offsets
    mov [bp-0Ah], ax
    mov [bp-0Ch], dx
    mov ax, bx
    and al, 7
    mov cl, same_strip.second - same_strip.rows
    mul cl
    neg ax
    add ax, same_strip.next-lib
    mov [bp-10h], ax
    mov cl, 3
    shr bx, cl
    inc bx
    mov [bp-0Eh], bx
    mov ax, [bp-1Ch]
    sub ax, strip
    mov dx, [bp-4]
    sub dx, strip
.left:
    mov si, [bp-1Ah]
    mov di, [bp-2]
    call same_strip
    jne .right
    mov bx, strip
    add [bp-1Ah], bx
    add [bp-2], bx
    sub [bp-16h], bx
    jmp short .left                 ; ends at the first change
.right:
    mov bx, [bp-16h]
    sub bx, strip
    jbe .done                       ; the change is in there
    mov si, [bp-1Ah]
    add si, bx
    mov di, [bp-2]
    add di, bx
    call same_strip
    jne .done
    sub word [bp-16h], strip
    jmp short .right
.done:
    ret

; ZF=1 if the strip at DS:SI and ES:DI is the same in all rows. AX and DX are
; the gaps between its rows. Clobbers BX, CX, SI, DI.
same_strip:
    mov bx, si
    mov cx, di
    add si, [bp-0Ah]
    add di, [bp-0Ch]
    cmpsw
    jne .done
    cmpsw
    jne .done
    mov si, bx
    mov di, cx
    mov cx, [bp-0Eh]
    jmp near [bp-10h]
%macro strip_row 0
    cmpsw
    jne .done
    cmpsw
    jne .done
    add si, ax
    add di, dx
%endmacro
.rows:
    strip_row
.second:
%rep 7
    strip_row
%endrep
.next:
    loop .rows
    test cx, cx
.done:
    ret

; Transparent images. Color 0 is transparent. The cache holds an image as runs
; of other pixels. A run starts with its distance from the end of the one
; before on a screen of 320 pixels, and with the address in the unrolled loop
; from which on it copies as many pixels as follow. So nothing has to be
; counted or tested. A row without pixels has a run of length 0.
%macro next_run 0
    lodsw
    add di, ax
    lodsw
    jmp ax
%endmacro

; Entry of the whole image DS:SI in BX. Make one if there is none. CF=1 if the
; image is clipped, cannot be stored or is gone after this frame. Clobbers AX,
; CX, DX.
runs_of:
    call whole
    jne .none
    cmp si, [cs:filled-lib]
    je .none
    mov dx, ds
    mov ax, si
    call find
    jc .new
    cmp word [cs:bx+c_length], 0
    jne .replaced
    mov cx, ds
    mov ds, [cs:bx+c_data]
    mov ax, [0]
    mov dx, [2]
    mov ds, cx
    cmp ax, [si]                    ; never draw beyond the image
    jne .replaced
    cmp dx, [si+2]
    je .done                        ; CF clear
.replaced:
    mov word [cs:bx+c_segment], 0
.new:
    call store
    jc .done
    mov [cs:bx+c_offset], si
    mov [cs:bx+c_segment], ds
    xor ax, ax                      ; CF clear
    mov [cs:bx+c_length], ax
    mov [cs:bx+c_sum], ax
    ret
.none:
    stc
.done:
    ret

; ZF=1 if nothing of the image DS:SI is clipped. Clobbers CX.
whole:
    mov cx, [bp-0Eh]
    cmp cx, [si+2]
    jne .no
    mov cx, [bp-10h]
    cmp cx, [si]
    jne .no
    cmp word [bp-8], 320
.no:
    ret

sprite_rows:                        ; was the loop at 0EF97h. DS:SI=image
    cld
    mov ax, ds
    mov bx, cs
    cmp ax, bx
    je .figure
    call runs_of
    jc .pixels
    cmp word [cs:bx+c_sum], 0
    je draw
.mirrored:
    mov di, [bp-6]
    add di, [bp-0Eh]
    mov ds, [cs:bx+c_data]
    mov si, runs
    jmp near mirrored
.pixels:
    jmp near draw_pixels
.figure:
    mov bx, [cs:figure-lib]
    call whole
    jne .part
    test byte [cs:turned+1-lib], 80h
    jnz .mirrored
    jmp short draw
.part:
    mov ax, [bp-0Ah]
    sub ax, 6
    sub ax, si
    xor dx, dx
    div word [si+2]
    push ax                         ; rows and columns left out
    push dx
    push word [bp-10h]
    push word [bp-0Eh]
    push word [bp-8]
    mov di, [bp-6]
    call draw_part
    jmp near drawn

draw:                               ; entry BX to ES:[bp-6]
    mov di, [bp-6]
    mov ds, [cs:bx+c_data]
    mov si, runs
    next_run
    times run_pairs movsw
even_run:                           ; the loop ends here for even lengths
    next_run
    times run_pairs movsw
odd_run:
    movsb
    next_run

; The same from right to left. DI is the left edge of the run before, or the
; right edge of the image.
%assign offset 2 * run_pairs - 2
mirrored_pairs:
%rep run_pairs
    lodsw
    xchg al, ah
    mov [es:byte di+offset], ax
%assign offset offset - 2
%endrep
mirrored:
    lodsw
    cmp ax, new_row
    jb .same_row
    sub ax, 2 * 320
.same_row:
    sub di, ax
    lodsw
    sub ax, even_run - lib
    jle .even
    sub ax, odd_run - even_run
    jg drawn
    dec di
    mov cl, [si]
    inc si
    mov [es:di], cl
.even:                              ; AX is minus the number of pairs
    mov cx, ax
    add di, ax
    add di, ax
    shl ax, 1
    shl ax, 1
    shl ax, 1
    sub ax, cx
    add ax, mirrored - lib
    jmp ax
drawn:                              ; in place of the length of a last run
    jmp near lib+22DBh
%if mirrored - mirrored_pairs != 7 * run_pairs || drawn < odd_run
    %error mirrored loop
%endif

; Draw a part of entry BX to ES:DI, mirrored if bit 15 of turned is set.
; Arguments: rows and columns to leave out, rows and columns to draw, bytes per
; row. Preserves DS and BP.
draw_part:
    push bp
    mov bp, sp
    push ds
    mov ds, [cs:bx+c_data]
    push word [2]                   ; [bp-4], width of the image
    mov ax, [bp+0Ah]
    add [bp+6], ax                  ; the first column on the right to leave out
    mov si, runs
    xor dx, dx                      ; column in the original
.next:
    lodsw
    cmp ax, new_row
    jb .same_row
    sub ax, 320
    sub word [bp+0Ch], 1
    jnc .same_row
    mov word [bp+0Ch], 0
    add di, [bp+4]
    dec word [bp+8]
    jz .done
.same_row:
    add dx, ax
    lodsw
    sub ax, even_run - lib
    jle .even
    sub ax, odd_run - even_run
    jg .done
    neg ax
    shl ax, 1
    inc ax
    jmp short .length
.even:
    neg ax
    shl ax, 1
.length:
    mov cx, ax
    mov ax, dx
    add dx, cx
    cmp word [bp+0Ch], 0
    jne .skip
    test byte [cs:turned+1-lib], 80h
    jz .placed
    mov ax, [bp-4]
    sub ax, dx
.placed:                            ; CX pixels from column AX on
    push cx
    push dx
    push si
    push di
    mov dx, ax
    mov bx, ax
    add bx, cx
    cmp bx, [bp+6]
    jle .right
    mov bx, [bp+6]
.right:
    cmp ax, [bp+0Ah]
    jge .left
    mov ax, [bp+0Ah]
.left:
    sub bx, ax
    jle .hidden
    add di, ax
    sub di, [bp+0Ah]
    sub ax, dx                      ; pixels left out on the left
    xchg bx, cx
    test byte [cs:turned+1-lib], 80h
    jnz .turned
    add si, ax
    rep movsb
    jmp short .hidden
.turned:
    add si, bx
    sub si, ax
.pixel:
    dec si
    mov al, [si]
    stosb
    loop .pixel
.hidden:
    pop di
    pop si
    pop dx
    pop cx
.skip:
    add si, cx
    jmp near .next
.done:
    lds ax, [bp-4]                  ; DS as saved
    mov sp, bp
    pop bp
    ret 10

; An image that is clipped or not in the cache, straight from its pixels.
; Look for the runs with string instructions. BX is the distance from the
; source to the destination.
draw_pixels:
    mov [bp-4], es
    mov di, [bp-0Ah]
    mov bx, [bp-6]
    sub bx, di
    mov ax, ds
    mov es, ax
.row:
    mov cx, [bp-0Eh]
.gap:
    xor ax, ax
    repe scasb
    je .end
    lea si, [di-1]
    repne scasb
    mov ax, di
    jne .edge
    dec ax
.edge:
    push di
    push cx
    mov cx, ax
    sub cx, si
    lea di, [bx+si]
    mov es, [bp-4]
    shr cx, 1
    rep movsw
    adc cx, cx
    rep movsb
    pop cx
    pop di
    mov ax, ds
    mov es, ax
    test cx, cx
    jnz .gap
.end:
    mov ax, [bp-0Ch]
    sub bx, ax
    add bx, [bp-8]
    sub ax, [bp-0Eh]
    add di, ax
    dec word [bp-10h]
    jnz .row
    jmp near lib+22DBh

copy_end:                           ; [bp-2] is the start of the last row
    mov bx, [bp-8]
    sub bx, [bp-0Ch]
    mov cx, [bp-16h]
    mov si, [bp-2]
    pushf
    pop ax
    cld
    test ax, 400h                   ; right-to-left overlapping copy
    jz .forward
    sub si, cx
    inc si
.forward:
    mov ax, [bp-4]
    test ax, ax
    js .send                        ; bottom to top, already at the first row
    call first_row
.send:
    call present
.done:
    push ss
    pop ds
    jmp near lib+5EDAh
mask_end:                           ; [bp-6] is one row past the last
    mov cx, [bp-10h]
    mov ax, [bp-0Ah]
    mov si, [bp-6]
    sub si, ax
    call last_row
    pop ds
    les ax, [bp+0Eh]
    jmp near lib+620Ah
sprite_end:
    mov cx, [bp-0Eh]
    mov si, [bp-6]
    mov ax, [bp-8]
    call last_row
    pop ds
    les ax, [bp+0Ch]
    jmp near lib+63F3h
fill_end:
    mov cx, [bp-4]
    mov si, dx
    mov ax, [bp-2]
    call last_row
    les ax, [bp+0Ah]
    jmp near lib+62EDh

; ES:SI = last row, CX = width, AX = stride. Nothing to do if clipped.
last_row:
    xor bx, bx
    xchg bx, [cs:rows-lib]
    test bx, bx
    jz first_row.done
    call first_row
    jmp short present
first_row:                          ; SI -= (BX-1)*AX
    dec bx
    mul bx
    inc bx
    sub si, ax
.done:
    ret

; Mode 13h starts with a black page and palette on the module. Copies to the
; display rely on an equal RAM copy.
clear_screen:
    push es
    push di
    push cx
    mov es, [cs:screen]
    cld
    xor di, di
    xor ax, ax
    mov cx, page_size / 2
    rep stosw
    pop cx
    pop di
    pop es
    jmp near lib+5DDAh

; Send BX rows of CX bytes at ES:SI if ES is the display. The same offset
; addresses its RAM copy and the Smart IO page. Clobbers AX, DX, SI, DI.
; After a failure wait for restore_display to send all of the RAM copy.
present:
    mov ax, es
    cmp ax, [cs:screen]
    jne .done
    cmp byte [cs:lost-lib], 0
    jne .done
    push ds
    mov ds, ax
    mov dx, si
    mov di, 320
    mov ah, 81h
    int 10h
    pop ds
    jc display_lost
.done:
    ret

; For restore_display. Clobbers the registers.
vga_send_screen:
    mov es, [cs:screen]
    xor si, si
    mov bx, 200
    mov cx, 320
    call present
    mov si, dac
    mov cx, 768
; The palette follows the last pixel. Send CX bytes at ES:SI in rows.
present_dac:
    mov bx, 1
.next:
    push cx
    cmp cx, 320
    jbe .size
    mov cx, 320
.size:
    push cx
    call present
    pop ax
    pop cx
    add si, ax
    sub cx, ax
    jnz .next
    ret

; Entry of the image with the key DX:AX in BX, or CF=1. Clobbers CX. Look first
; where an image with the same bits 1-6 has been before.
find:
    mov bx, ax
    and bx, 2 * hint_count - 2
    mov bx, [cs:bx+hints]
    cmp bx, [cs:cache_used-lib]
    jae .search
    cmp ax, [cs:bx+c_offset]
    jne .search
    cmp dx, [cs:bx+c_segment]
    jne .search
    push es                         ; CF clear
    push di
    jmp short .found
.search:
    push es
    push di
    push cs
    pop es
    mov di, c_offset
    mov cx, [cs:cache_used-lib]
    shr cx, 1
.scan:
    jcxz .none
    repne scasw
    jne .none
    lea bx, [di - c_offset - 2]
    cmp dx, [cs:bx+c_segment]
    jne .scan
    mov di, ax
    and di, 2 * hint_count - 2      ; CF clear
    mov [cs:di+hints], bx
.found:
    mov es, [cs:bx+c_data]
    mov byte [es:block_found], 1
.end:
    pop di
    pop es
    ret
.none:
    stc
    jmp short .end

; Forget the runs of an image at DX:AX in the heap. Clobbers BX, CX.
forget:
    call find
    jc .done
    mov word [cs:bx+c_segment], 0
.done:
    ret

; The loader as the function that draws the figures calls it, with that one's
; frame in BP. Return only the size of a figure from the cache. The blit then
; finds its runs. No other mode reads them, so fill a buffer for those.
load_figure:                        ; (*color, far *source)
    cmp byte [cs:video-lib], 5
    je .vga
    jmp near lib+81B6h
.vga:
    mov ax, [bp-12h]                ; bit 15 if it faces right
    mov [cs:turned-lib], ax
    mov ax, [bp-0Ah]
    push bp
    mov bp, sp
    push ax                         ; mode
    cld
    push word [bp+0Ah]
    push word [bp+8]
    push word [bp+6]
    push cs
    call cache_image
    jc .load
    cmp word [bp-2], transparent
    jne .fill
    mov [cs:figure-lib], bx
    push ds
    mov ds, [cs:bx+c_data]
    mov ax, [0]
    mov bx, [2]
    mov dx, cs
    mov ds, dx
    mov [figure_header-lib], ax
    mov [figure_header+2-lib], bx
    or bx, [turned-lib]             ; the game's own mark for a mirrored image
    mov [figure_header+4-lib], bx
    pop ds
    mov ax, figure_header - lib
    jmp short .done
.fill:
    mov [cs:wanted-lib], bx
.load:
    push word [bp+0Ah]
    push word [bp+8]
    push word [bp+6]
    push cs
    call near lib+81B6h
    mov word [cs:wanted-lib], -1
.done:
    mov sp, bp
    pop bp
    retf 6

free_figure:                        ; (far *image)
    mov bx, sp
    mov ax, cs
    cmp [ss:bx+6], ax
    je .done
    jmp near lib+8C5Ah
.done:
    retf

; Entry of a packed image in BX. Unpack and store it if it is not there. CF=1
; if this is not possible.
cache_image:                        ; (*color, far *source)
    push bp
    mov bp, sp
    push si
    push di
    mov ax, [bp+8]
    mov dx, [bp+0Ah]
    call find
    jc .miss
    mov cx, [cs:bx+c_length]
    jcxz .replaced
    push bx
    call source_sum
    mov ax, bx
    pop bx
    cmp ax, [cs:bx+c_sum_high]
    jne .replaced
    cmp dx, [cs:bx+c_sum]
    je .done                        ; CF clear
.replaced:
    mov word [cs:bx+c_segment], 0
.miss:
    call convert
    jnc .stored
    push word [bp+0Ah]
    push word [bp+8]
    push word [bp+6]
    push cs
    call near lib+81B6h             ; DX:AX = image in a new buffer
    test dx, dx
    jz .none                        ; the game reports it when it matters
    push dx                         ; arguments of free
    push ax
    mov cx, [cs:source_end-lib]
    sub cx, [bp+8]
    jbe .not_packed
    sub cx, 6
    ja .packed
.not_packed:
    stc
    jmp short .free
.packed:
    push cx
    push ds
    mov ds, dx
    mov si, ax
    call store
    pop ds
    pop cx
    jc .free
    call .add
.free:
    pop ax
    pop dx
    push bx
    pushf
    push dx
    push ax
    push cs
    call near lib+8C5Ah
    add sp, 4
    popf
    pop bx
.done:
    pop di
    pop si
    pop bp
    retf 6
.none:
    stc
    jmp short .done
.stored:
    call .add
    jmp short .done
.add:                               ; the key for entry BX. CX=length
    mov [cs:bx+c_length], cx
    mov ax, [bp+8]
    mov [cs:bx+c_offset], ax
    mov ax, [bp+0Ah]
    mov [cs:bx+c_segment], ax
    push bx
    call source_sum
    mov ax, bx
    pop bx
    mov [cs:bx+c_sum], dx
    mov [cs:bx+c_sum_high], ax
    clc
    ret

; Turn an image with 4 bits per pixel into runs without a detour through a
; buffer with a byte for each. The arguments are those of cache_image. Return
; its entry in BX and the length of the packed data in CX. CF=1 if this is not
; possible, for any reason, and nothing has changed.
convert:
    push ds
    lds si, [bp+8]
    mov di, [si+2]
    lea bx, [di-1]
    cmp bx, new_row
    jae .no
    lea cx, [di+1]
    shr cx, 1                       ; bytes per row
    mov ax, [si]                    ; rows
    push cx                         ; row_step and step of format 3
    mov dx, 1
    cmp byte [si+5], 0B3h           ; formats as in load_image
    je .format
    pop dx
    mov dx, ax
    cmp byte [si+5], 0B4h
    jne .no
    mov bx, 1
    push bx
.format:
    push dx
    push ax
    mul cx
    jc .unsuitable
    dec ax
    cmp ax, unpacked_max
    jae .unsuitable
    push cx
    push di
    push bp
    push ax
    mov word [cs:reserve-lib], small_block / 16
    call new_entry
    pop bp
    add bp, unpacked + 1            ; end of the output
    inc si                          ; new_entry has read the size
    inc si
    call expand
    pop bp
    pop di
    pop cx
    pop word [es:rows_left]
    pop dx
    pop word [es:row_step]
    pop ds
    push ds
    push si                         ; end of the source
    push dx
    call color_mask
    pop si                          ; step
    push bp
    mov bp, dx
    push es
    pop ds
    mov dx, si
    mov si, unpacked
    mov ax, [cs:room_end-lib]
    mov [room_left], ax
    mov ax, cx
    shl ax, 1
    mov [pairs_size], ax
    mov [distance], ax
    test di, 1
    jz .even
    mov ax, cx                      ; clear the unused half of the last pairs
    dec ax
    push dx
    mul dx
    pop dx
    mov bx, ax
    mov cx, [rows_left]
.half:
    and byte [bx+si], 0F0h
    add bx, [row_step]
    loop .half
.even:
    mov es, [cs:cache_next-lib]
    mov di, runs
.row:
    push si
    mov cx, [pairs_size]
    shr cx, 1
    xor bh, bh
.gap:
    mov bl, [si]
    add si, dx
    test bl, bl
    loopz .gap
    jz .row_done
    shl bx, 1
    mov bx, [bx+pairs]
    and bx, bp
.start:                             ; CX pairs follow the one in BX
    mov ax, [distance]
    sub ax, cx
    sub ax, cx
    dec ax
    dec ax
    test bl, bl
    jz .second
    stosw
    stosw                           ; the length follows
    mov [run_start], di
    mov ax, bx
    test ah, ah
    jz .first
    stosw
    jcxz .to_edge
.run:
    xor bh, bh
    mov bl, [si]
    add si, dx
    shl bx, 1
    mov ax, [bx+pairs]
    and ax, bp
    test al, al
    jz .ended
    test ah, ah
    jz .first_only
    stosw
    loop .run
.to_edge:
    xor ax, ax
    call .end_run
.row_done:
    pop si
    add si, [row_step]
    mov ax, [distance]
    cmp ax, [pairs_size]
    jb .has_runs
    sub ax, [pairs_size]            ; no pixels at the start of the row
    stosw
    mov ax, even_run - lib
    stosw
    mov ax, [pairs_size]
.has_runs:
    add ax, 320
    mov [distance], ax
    cmp di, [room_left]
    ja .failed
    dec word [rows_left]
    jnz .row
    call add_entry
    pop bp
    pop cx
    pop ds
    sub cx, [bp+8]
    sub cx, 6                       ; CF clear
    ret
.failed:
    pop bp
    pop cx
    jmp short .no
.unsuitable:
    pop ax
    pop dx
    pop cx
.no:
    pop ds
    stc
    ret
.second:                            ; a run starts at the second pixel
    inc ax
    stosw
    stosw
    mov [run_start], di
    mov al, bh
    stosb
    jcxz .to_edge
    jmp short .run
.ended:                             ; before this pair
    mov bx, ax
    mov ax, cx
    shl ax, 1
    call .end_run
    dec cx
    test bh, bh
    jz .more
    jmp near .start
.first_only:                        ; and after its first pixel
    dec cx
.first:
    stosb
    mov ax, cx
    shl ax, 1
    inc ax
    call .end_run
.more:
    xor bh, bh
    jcxz .last
    jmp near .gap
.last:
    jmp near .row_done
.end_run:                           ; AX=distance from there to the edge
    mov [distance], ax
    push bx
    mov bx, [run_start]
    mov ax, di
    sub ax, bx
    cmp ax, 2 * run_pairs
    jbe .fits
    mov word [room_left], 0         ; leave it to store
.fits:
    shr ax, 1
    jnc .pairs
    sub ax, odd_run - even_run
.pairs:
    neg ax
    add ax, even_run - lib
    mov [es:bx-2], ax
    pop bx
    ret

; The image loader, after it has allocated the buffer at [bp-4]. The packed
; source is at [bp+8] with its flags in [bp-8]. SI and DI are free.
load_image:                         ; was mov bx, [bp-10h]
    cld
    cmp byte [cs:video-lib], 5
    jne .slow                       ; two bits per pixel
    mov word [cs:source_end-lib], 0
    mov bx, [cs:wanted-lib]
    cmp bx, -1
    jne fill_image
    mov ax, [bp-4]                  ; whatever has been here before
    mov dx, [bp-2]
    call forget
    mov bx, [bp-10h]
    mov ax, [bx]
    and ah, 7Fh                     ; 4 bits per pixel, format 3 or 4 below
    cmp ah, 33h
    je .check
    cmp ah, 34h
    jne .slow
.check:
    cmp word [bp-14h], 0
    jne .slow
    cmp word [bp-12h], unpacked_max + 6
    jbe unpack
.slow:
    mov bx, [bp-10h]
    jmp near lib+828Dh

; Turn the runs of entry BX back into pixels.
fill_image:
    les di, [bp-4]
    mov [cs:filled-lib], di
    push ds
    mov ds, [cs:bx+c_data]
    mov si, [0]                     ; rows
    mov cx, [2]
    pop ds
    mov ax, si
    stosw
    mov ax, cx
    stosw
    or ax, [cs:turned-lib]          ; the game does not mirror it again
    stosw
    xor ax, ax                      ; arguments of draw_part
    push ax
    push ax
    push si
    push cx
    push cx
    mov ax, cx
    mul si
    mov cx, ax
    xor al, al
    push di
    rep stosb
    pop di
    call draw_part
    jmp near lib+83CCh

; Unpack DS:SI to the scratch area up to BP. Return the end of the source in SI
; and the scratch segment in ES. Preserves DS and BP.
; A flag byte announces eight items from bit 0 on: a literal byte (1) or
; two bytes with a length of 3..66 and a position in the ring.
expand:
    mov es, [cs:scratch-lib]
    mov di, unpacked
.flags:
    lodsb
    mov dl, al
    mov dh, 8
.item:
    shr dl, 1
    jnc .match
    movsb
.next:
    cmp di, bp
    jae .done
    dec dh
    jnz .item
    jmp short .flags
.match:
    lodsw
    xchg al, ah
    mov cl, ah
    shr cl, 1
    shr cl, 1
    xor ch, ch
    add cx, 3
    mov bx, di                      ; distance 1..1024 back
    sub bx, ax
    dec bx
    and bx, 3FFh
    not bx
    push si
    lea si, [bx+di]
    mov ax, ds
    push es
    pop ds
    rep movsb
    mov ds, ax
    pop si
    jmp short .next
.done:
    ret

; Mask for two pixels in DX. The color row as in the loader: number of the
; lowest bit set in the word at [bp+6].
color_mask:
    mov bx, [bp+6]
    mov ax, [bx]
    mov dx, 0F0Fh
    test ax, ax
    jz .done
.bit:
    shr ax, 1
    jc .done
    add dx, 1010h
    jmp short .bit
.done:
    ret

; Formats 3 (rows) and 4 (columns) differ only in the order of the bytes.
unpack:
    push ds
    push bp
    lds si, [bp+8]
    add si, 6
    mov bp, [bp-12h]
    add bp, unpacked - 6            ; end of the output
    call expand
    pop bp
    pop ds
    mov [cs:source_end-lib], si
    call color_mask
    les bx, [bp+8]
    mov ax, [es:bx+2]               ; width
    mov cx, [es:bx+4]               ; packed bytes per row, set by the loader
    mov bx, [es:bx]                 ; height
    les di, [bp-4]
    mov [es:di], bx
    mov [es:di+2], ax
    mov [es:di+4], ax
    add di, 6
    push ds
    push bp
    mov ds, [cs:scratch-lib]
    mov si, [bp-10h]
    test byte [ss:si+1], 4
    mov si, unpacked
    mov bp, ax
    jz .rows

    ; Columns from right to left, so that the unused half of the last pair
    ; of a row is overwritten. Keep the byte after the image.
    push di
    push cx
    push dx
    mul bx
    add di, ax
    pop dx
    pop cx
    mov al, [es:di]
    xchg di, [cs:guard-lib]
    mov [cs:guard+2-lib], al
    pop di
    push cx
    dec cx
    mov ax, bx
    push dx
    push ax
    mul cx
    add si, ax                      ; last column of the data
    pop ax
    pop dx
    add di, cx
    add di, cx                      ; and of the image
    pop cx
.column:
    push cx
    push di
    push si
    mov cx, bx
    push bx
.pixels:
    lodsb
    xor bh, bh
    mov bl, al
    shl bx, 1
    mov ax, [bx+pairs]
    and ax, dx
    mov [es:di], ax
    add di, bp
    loop .pixels
    pop bx
    pop si
    pop di
    pop cx
    sub si, bx
    dec di
    dec di
    loop .column
    mov di, [cs:guard-lib]
    mov al, [cs:guard+2-lib]
    mov [es:di], al
    jmp short .finished
.rows:
    push cx
    push bp
    push bx
    shr bp, 1                       ; full pairs per row
    mov cx, bp
    jcxz .odd
.pair:
    lodsb
    xor bh, bh
    mov bl, al
    shl bx, 1
    mov ax, [bx+pairs]
    and ax, dx
    stosw
    loop .pair
.odd:
    pop bx
    pop bp
    pop cx
    test bp, 1
    jz .even
    lodsb
    push bx
    xor bh, bh
    mov bl, al
    shl bx, 1
    mov al, [bx+pairs]
    pop bx
    and al, dl
    stosb
.even:
    dec bx
    jnz .rows
.finished:
    pop bp
    pop ds
    jmp near lib+83CCh              ; as after the original unpacker

; Keep the image at DS:SI, header first, as runs of pixels. Return its entry in
; BX. The caller has to add the key. CF=1 if it is not suitable or too large.
; Clobbers AX, CX, DX.
store:
    push es
    push di
    push bp
    push si
    mov ax, [si+2]
    cmp ax, [si+4]                  ; one byte per pixel?
    jne .unsuitable
    dec ax
    cmp ax, new_row
    jae .unsuitable
    cmp word [si], 0
    jne .try
.unsuitable:
    stc
    jmp near .done
.full:
    pop si
    push si
    mov ax, large_block / 16
    cmp ax, [cs:reserve-lib]
    je .unsuitable
    jmp short .reserve
.try:
    mov ax, small_block / 16
.reserve:
    mov [cs:reserve-lib], ax
    mov cx, [si+2]
    mov [cs:row_size-lib], cx
    call new_entry
    mov ax, [si-4]                  ; rows
    mul word [cs:row_size-lib]
    inc si
    inc si
    add ax, si
    mov [cs:source_rows_end-lib], ax
    mov bx, di                      ; end of the runs
    mov di, si
    mov bp, si                      ; BP+address = distance from the last run
    neg bp
    push ds
    pop es
.row:
    mov cx, [cs:row_size-lib]
    xor ax, ax
    repe scasb
    je .empty
.run:
    lea si, [di-1]
    repne scasb                     ; ZF=0 if CX=0
    mov dx, di
    jne .edge
    dec dx
.edge:
    push cx
    push di
    mov cx, dx
    sub cx, si
    lea ax, [bp+si]
    mov bp, dx
    neg bp
    mov es, [cs:cache_next-lib]
    mov di, bx
.piece:
    stosw
    cmp cx, 2 * run_pairs
    ja .long
    shr cx, 1
    mov ax, cx
    jc .odd
    neg ax
    add ax, even_run - lib
    stosw
    rep movsw
.copied:
    mov bx, di
    mov ax, ds
    mov es, ax
    pop di
    pop cx
    jcxz .row_done
    xor ax, ax
    repe scasb
    jne .run
.row_done:
    mov ax, 320
    sub ax, [cs:row_size-lib]
    add bp, ax
    cmp bx, [cs:room_end-lib]
    ja .full
    cmp di, [cs:source_rows_end-lib]
    jne .row

    mov es, [cs:cache_next-lib]
    mov di, bx
    call add_entry
.done:
    pop si
    pop bp
    pop di
    pop es
    ret
.odd:
    neg ax
    add ax, odd_run - lib
    stosw
    rep movsw
    movsb
    jmp short .copied
.long:
    mov ax, even_run - run_pairs - lib
    stosw
    push cx
    mov cx, run_pairs
    rep movsw
    pop cx
    sub cx, 2 * run_pairs
    xor ax, ax
    jmp near .piece
.empty:                             ; a run of no pixels at its start
    push di
    mov si, di
    sub si, [cs:row_size-lib]
    mov es, [cs:cache_next-lib]
    mov di, bx
    lea ax, [bp+si]
    stosw
    mov ax, even_run - lib
    stosw
    mov bx, di
    mov bp, si
    neg bp
    mov ax, ds
    mov es, ax
    pop di
    jmp near .row_done
; Most bytes for a row: runs of one pixel, or a single one.
row_room equ (new_row / 2 * 5 + 4 + 15) & ~15
; Enough for the prince with room for another row, and for any other image.
small_block equ 720 + row_room
large_block equ 4096

; Start a block with the size of the image at DS:SI. Return the place for its
; runs in ES:DI. SI is after the size. Clobbers AX, BX, CX, DX.
new_entry:
    mov dx, [cs:free_end-lib]
    mov ax, dx
    sub ax, [cs:cache_next-lib]
    cmp ax, [cs:reserve-lib]
    jb .more
    mov cl, 4
    shl ax, cl
    sub ax, row_room
    mov [cs:room_end-lib], ax
    push cs
    pop es
    mov di, c_segment
    mov cx, cache_entries
    xor ax, ax
    repne scasw
    jne .more                       ; no entry is free
    lea bx, [di - c_segment - 2]
    mov [cs:new_index-lib], bx
    cmp bx, [cs:cache_used-lib]
    jb .known
    add word [cs:cache_used-lib], 2
.known:
    mov es, [cs:cache_next-lib]
    xor di, di
    movsw
    movsw
    mov di, runs
    ret
.more:
    cmp dx, [cs:cache_end-lib]
    je .again
    mov es, dx
    mov bx, [es:block_entry]
    mov ax, [es:block_size]
    test bh, bh
    jnz .skip                       ; the gap
    cmp dx, [cs:bx+c_data]
    jne .free
    cmp word [cs:bx+c_segment], 0
    je .free
    cmp byte [es:block_found], 0
    jne .spare
    mov word [cs:bx+c_segment], 0
.free:
    add [cs:free_end-lib], ax
    jmp near new_entry
.spare:
    mov byte [es:block_found], 0
.skip:
    add dx, ax
    jmp short .move
.again:
    mov dx, [cs:cache_start-lib]
.move:                              ; the free room to DX, leave a block behind
    mov ax, [cs:cache_next-lib]
    mov es, ax
    sub ax, [cs:free_end-lib]
    je .moved
    neg ax
    mov [es:block_size], ax
    mov word [es:block_entry], 0
.moved:
    mov [cs:cache_next-lib], dx
    mov [cs:free_end-lib], dx
    jmp near new_entry

; Finish it with ES:DI at the end of the runs. Return its entry in BX and CF=0.
; Clobbers AX, CX.
add_entry:
    xor ax, ax
    stosw
    mov ax, drawn - lib
    stosw
    lea ax, [di+15]
    mov cl, 4
    shr ax, cl
    mov bx, [cs:new_index-lib]
    mov [es:block_entry], bx
    mov [es:block_size], ax
    mov byte [es:block_found], 0
    mov [cs:bx+c_data], es
    add [cs:cache_next-lib], ax     ; CF clear
    ret

; CX=length of the packed data. Return a checksum of it, the size, flags
; and color in BX:DX. DS=game. Clobbers AX, CX, SI.
source_sum:
    push ds
    mov bx, [bp+6]
    mov bx, [bx]
    lds si, [bp+8]
    mov dx, [si+4]
    add dx, [si]
    add bx, dx
    add dx, [si+2]
    add bx, dx
    add si, 6
    shr cx, 1
    jnc .words
    lodsb
    xor ah, ah
    add dx, ax
    add bx, dx
.words:
    push cx
    and cx, 3
    jz .blocks
.word:
    lodsw
    add dx, ax
    add bx, dx
    loop .word
.blocks:
    pop cx
    shr cx, 1
    shr cx, 1
    jz .done
.block:
%rep 4
    lodsw
    add dx, ax
    add bx, dx
%endrep
    loop .block
.done:
    pop ds
    ret

; The unpackers end with SI after the packed data.
run_end:
    mov [cs:source_end-lib], si
    pop ds
    pop si
    pop di
    pop bp
    mov sp, bp
    pop bp
    retf 0Eh
column_end:
    push ss
    pop ds
    mov [cs:source_end-lib], si
    push word [bp-2]
    jmp near lib+7AF3h
linear_end:
    push ss
    pop ds
    mov [cs:source_end-lib], si
    push word [bp-2]
    jmp near lib+7A28h

; Each time a level starts, between loading it and drawing it: unpack the most
; frequent images of the prince. The game unpacks one per frame otherwise,
; which takes up to 30 ms. For those that are still there from the last start
; this only compares the checksums.
prepare:                            ; two words on the stack for 132FFh
    push si
    cmp byte [cs:video-lib], 5
    jne .done
    cld
    mov si, prepared - lib
.next:
    cs lodsb
    xor ah, ah
    mov bx, [prince_images]
    cmp ax, [bx]                    ; number of images
    jae .loaded
    shl ax, 1
    shl ax, 1
    add bx, ax
    push word [bx+8]
    push word [bx+6]
    push word [prince_color]
    push cs
    call cache_image
    jc .done
.loaded:
    cmp si, prepared.end - lib
    jne .next
.done:
    pop si
    jmp near lib+667Fh

; Image numbers. Measured on recorded play: time saved per byte of cache.
prepared:
    db 14                                               ; standing
    db 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13     ; running
    db 44, 45, 46, 47, 48, 49, 50, 51                   ; turning
    db 64, 65, 67                                       ; while running
    db 80, 81, 82, 92, 95                               ; jumping, grabbing
    db 112, 113, 114, 115, 116, 118, 119, 120, 121, 77, 78, 79; falling, landing, getting up
    db 133, 134, 135, 143, 144                          ; careful steps
.end:

; Mirror an image in place: far pointer at [bp+0Eh], rows, width.
mirror:
    push bp
    mov bp, sp
    push ds
    push si
    push di
    cld
    mov ax, [bp+0Eh]
    sub ax, 6
    mov dx, [bp+10h]
    call find
    jc .strips
    xor byte [cs:bx+c_sum], 1       ; draw its runs from the other side
.strips:
    lds di, [bp+0Eh]
    mov ax, [bp+0Ah]
.strip:                             ; from the edges to the middle
    push ax
    push di
    push bp
    mov dx, [bp+0Ch]
    mov bp, [bp+0Ah]
    mov si, di
    add si, ax
    mov cx, ax
    and cx, 3                       ; pixels left in the middle
    shr ax, 1
    shr ax, 1                       ; words from each side
    cmp ax, swap_words
    jbe .fits
    mov ax, swap_words
    xor cx, cx
.fits:
    lea bx, [di - 2 * swap_words]
    add bx, ax
    add bx, ax
    sub si, ax
    sub si, ax
    mov ah, (.swapped - .swap) / swap_words
    mul ah
    neg ax
    add ax, .swapped - lib
    mov di, ax
    jmp di                          ; unrolled as well
.swap:
%assign offset 0
%rep swap_words
    mov ax, [byte si + 2 * swap_words - 2 - offset]
    xchg al, ah
    xchg ax, [byte bx + offset]
    xchg al, ah
    mov [byte si + 2 * swap_words - 2 - offset], ax
%assign offset offset + 2
%endrep
.swapped:
    jcxz .next
    mov al, [si-1]                  ; two or three, the center stays
    xchg al, [bx + 2 * swap_words]
    mov [si-1], al
.next:
    add bx, bp
    add si, bp
    dec dx
    jz .turned
    jmp di
.turned:
    pop bp
    pop di
    pop ax
    add di, 2 * swap_words
    sub ax, 4 * swap_words
    cmp ax, 3                       ; those have been the middle
    jg .strip
    pop di
    pop si
    pop ds
    pop bp
    retf 0Ch

; DAC readback for palette fades. The RGB triplets follow the last
; pixel in RAM and use the same offsets in the Smart IO protocol.
read_dac:
    push bp
    mov bp, sp
    push ds
    push es
    push di
    push si
    mov ds, [cs:screen]
    les di, [bp+6]
    mov si, [bp+0Ch]
    mov cx, [bp+0Ah]
    call palette_range
    jc .end
    cld
    rep movsb
.end:
    pop si
    pop di
    pop es
    pop ds
    pop bp
    retf 8
palette_range:
    mov ax, si
    add ax, cx
    jc .invalid
    cmp ax, 256
    ja .invalid
    mov ax, si
    shl si, 1
    add si, ax
    add si, dac
    mov ax, cx
    shl cx, 1
    add cx, ax
    ret
.invalid:
    stc
    ret
write_color:
    push bp
    mov bp, sp
    push es
    push cx
    push si
    push di
    mov es, [cs:screen]
    mov si, [bp+0Eh]
    mov cx, 1
    call palette_range
    jc .end
    cld
    mov di, si
    mov al, [bp+0Ch]
    stosb
    mov al, [bp+0Ah]
    stosb
    mov al, [bp+8]
    stosb
    call present_dac
.end:
    pop di
    pop si
    pop cx
    pop es
    pop bp
    retf 10
write_dac:
    push bp
    mov bp, sp
    push ds
    push es
    push si
    push di
    mov es, [cs:screen]
    mov si, [bp+0Eh]
    mov cx, [bp+0Ch]
    call palette_range
    jc .end
    cld
    mov di, si
    push si
    push cx
    lds si, [bp+8]
    mov ax, ds
    or ax, si
    jz .black
    rep movsb
    jmp short .send
.black:
    rep stosb
.send:
    pop cx
    pop si
    jcxz .end
    call present_dac
.end:
    pop di
    pop si
    pop es
    pop ds
    pop bp
    retf 10

; Variables of the cache.
%macro cache_field 1
%1 equ $ - lib
    times cache_entries dw 0
%endmacro
    cache_field c_offset
    cache_field c_segment
    cache_field c_length        ; of the packed source, 0 for an image in the heap
    cache_field c_sum           ; or 1 if the runs are its mirror image
    cache_field c_sum_high
    cache_field c_data          ; segment of the block
hint_count equ 64
hints equ $ - lib               ; entries by bits 1-6 of the offset
    times hint_count dw 0
scratch: dw 0                   ; segments
cache_start: dw 0
cache_end: dw 0
cache_next: dw 0                ; free from here
free_end: dw 0                  ; up to here
cache_used: dw 0                ; two per entry
new_index: dw 0                 ; where the next one goes
reserve: dw 0                   ; free paragraphs to start an image with
source_end: dw 0                ; set by the unpackers
wanted: dw -1                   ; entry that the loader has to return, or -1
filled: dw 0                    ; the buffer it has used last for that
figure: dw 0                    ; entry to draw for figure_header
turned: dw 0                    ; bit 15 if this figure faces right
figure_header: dw 0, 0, 0       ; what the game gets to see of it
room_end: dw 0                  ; variables of store
row_size: dw 0
source_rows_end: dw 0
guard: dw 0, 0
