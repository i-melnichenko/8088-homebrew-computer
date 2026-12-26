; Board adapter for the supplied DOS Prince of Persia 1.3 only.
; The image builder checks SHA-256. Keep MZ header, relocation sites,
; segment sizes and resource offsets in place. Replaced game functions
; keep their address, arguments, results and variables.
;
; This file holds all places that change in the original and what both video
; modes share. vga.inc and cga.inc hold the drawing for one mode each.
BITS 16
CPU 8086
ORG 0

header equ 0940h
driver_segment equ 0CC80h       ; in the load module
lib equ $$ + header + driver_segment
game equ $$ + header            ; segment of the game logic
%macro original_to 1
    incbin "PRINCE.EXE", ($-$$), (header + %1 - ($-$$))
%endmacro

keys equ 299Eh                  ; make/break table, indexed by XT scan code
dac equ 64000                   ; the palette follows the last pixel of mode 13h
wait_vector equ 64h
pit_per_tick equ 19886          ; 1193182 Hz / 60
lost_limit equ 60 * 10          ; give up after ten seconds without a display

original_to 0Ch                 ; first far call from main, keep segment fixup
    dw allocate - lib

original_to 171Ah               ; Shift action independent of BDA modifiers
    mov al, [keys+2Ah]
    sub [4EB6h], al
    retf

; Select VGA or CGA, even if a command-line switch or CONFIG.DAT requests a
; driver whose storage now holds our code.
original_to 17F0h               ; looks for the first switch. Keep segment fixup
    dw video_mode - lib
original_to 17F4h
    mov [bp-2], ax
    jmp near $$+header+18C8h

original_to 257Ah               ; no sound, even if a switch or CONFIG.DAT requests it
    nop
    nop

original_to 4DD4h               ; level loaded, nothing drawn yet. Keep segment fixup
    dw prepare - lib            ; was the sound driver's stop, 667Fh

original_to 51D1h               ; frame wait, was cmp word [34C8h], 0
    int wait_vector
    or ax, ax
    nop

; The compiled originals reload every operand from the stack and call each
; other for every tile. Same arguments, results and variables below.
original_to 5939h               ; edges of the tiles beside a character
find_edges:                     ; (row, *rooms, *edges), one get_tile per tile
    push bp
    mov bp, sp
    push si
    push di
    mov al, [3F27h]
    cbw
    mov di, ax                  ; room
    mov al, [4286h]
    cbw
    mov si, ax                  ; column
    mov al, [si+25BDh]
    xor ah, ah
    add ax, 7
    mov [4E0Ah], ax
    jmp short .check
.next:
    push di
    push si
    push word [bp+0Ah]
    push cs
    call near get_tile
    mov bx, tile_classes - game
    cs xlatb
    mov bl, al
    xor bh, bh
    mov dx, 0FFh                ; left and right edge of an open tile
    xor cx, cx
    test bx, bx
    jz .open
    mov al, [bx+25CCh]
    cbw
    mov dx, [4E0Ah]
    mov cx, dx
    add dx, ax
    mov al, [bx+25D2h]
    cbw
    sub cx, ax
    add cx, 0Dh
.open:
    xor al, al
    cmp dx, [44F4h]
    jge .right
    mov al, 0Fh
.right:
    cmp cx, [3F1Ch]
    jle .store
    or al, 0F0h
.store:
    mov bx, [452Eh]
    push bx
    add bx, [bp+6]
    mov [bx], al
    pop bx
    add bx, [bp+8]
    mov al, [4526h]
    mov [bx], al
    add word [4E0Ah], 0Eh
    inc si
.check:
    mov al, [4E08h]
    cbw
    cmp si, ax
    jle .next
    pop di
    pop si
    pop bp
    retf 6
%if ($-$$) > header+59DAh
    %error find_edges overlaps the next function
%endif

original_to 714Eh               ; get_tile(room, column, row)
get_tile:
    push bp
    mov bp, sp
    push si
    mov cx, [bp+0Ah]
    mov [4526h], cx
    mov ax, [bp+8]
    mov [452Eh], ax
    mov bx, [bp+6]
    mov [4532h], bx
    cmp ax, 10
    jae .outside
    cmp bx, 3
    jae .outside
.inside:
    jcxz .none
    shl bx, 1
    add al, [bx+2386h]          ; first tile of the row
    mov [44E7h], al
    xor ah, ah
    mov si, ax
    mov ax, cx
    call near select_room
    mov bx, [677Ah]
    mov al, [bx+si]
    and ax, 1Fh
.store:
    mov [44F7h], al
    pop si
    pop bp
    retf 6
.none:
    mov ax, 14h
    jmp short .store
.outside:
    jmp near neighbor_tile
%if ($-$$) > header+71A5h
    %error get_tile overlaps the next function
%endif

original_to 8117h               ; kind of obstacle for a tile
tile_class:
    mov bx, sp
    mov al, [bx+4]
    cmp al, 20h
    jb .known
    xor al, al
.known:
    mov bx, tile_classes - game
    cs xlatb
    xor ah, ah
    retf 2
tile_classes:
    db 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 2, 0, 0
    db 0, 0, 3, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
%if ($-$$) > header+8159h
    %error tile_classes overlaps the next function
%endif

original_to 0A2DDh              ; redraw what is marked on one tile
    jmp near redraw_tile
original_to 0A3CAh              ; get_tile_to_draw(room, column, row, *tile, *modifier, missing)
    push bp
    mov bp, sp
    push si
    mov bx, [bp+10h]
    mov si, [bp+0Eh]
    mov cx, [bp+0Ch]
    mov dl, [bp+6]
    call tile_to_draw
    mov bx, [bp+0Ah]
    mov [bx], al
    mov bx, [bp+8]
    mov [bx], ah
    xor ah, ah
    pop si
    pop bp
    retf 0Ch

; BX=room, SI=column, CX=row, DL=tile of a missing room. Return AL=tile and
; AH=modifier. Clobbers BX, CX, SI.
tile_to_draw:
    shl cx, 1
    inc si
    jz .left
    test bx, bx
    jz .none
    mov bx, cx
    add si, [bx+2386h]
    mov bx, [677Ah]
    mov al, [bx+si-1]
    and al, 1Fh
    mov bx, [6178h]
    mov ah, [bx+si-1]
.check:
    cmp al, 6
    je .plate
    cmp al, 15
    je .opener
    ret
.left:                          ; column -1 is kept aside for the row
    mov bx, cx
    mov ax, [bx+4EC8h]
    jmp short .check
.none:
    mov al, dl
    xor ah, ah
    jmp short .check
.plate:
    call .pressed
    jbe .done
    mov al, 5
.done:
    ret
.opener:
    call .pressed
    jbe .done
    mov ax, 1
    ret
.pressed:
    mov bl, ah
    xor bh, bh
    add bx, [4E5Ah]
    mov bl, [bx]
    and bl, 1Fh
    cmp bl, 1
    ret

redraw_tile:                    ; most tiles have nothing marked
    mov bx, sp
    mov bx, [bx+4]
    mov al, [bx+675Ch]
    or al, [bx+4260h]
    or al, [bx+36A8h]
    or al, [bx+45DEh]
    or al, [bx+4E18h]
    or al, [bx+3680h]
    or al, [bx+60EEh]
    jnz .marked
    retf 2
.marked:                        ; load it only now, not for every tile
    push cs
    call near load_tile
    push bp
    mov bp, sp
    jmp near game+0A2E0h
%if ($-$$) > header+0A487h
    %error tile_to_draw overlaps the next function
%endif

original_to 0A487h              ; load the tile being drawn and its left neighbor
load_tile:
    push si
    mov dl, 14h
    cmp word [4530h], 2
    jne .row
    mov dl, 1
.row:
    mov bx, [4298h]
    mov si, [3F00h]
    mov cx, [4530h]
    call tile_to_draw
    mov [4EBDh], al
    mov [4524h], ah
    mov bx, [4298h]
    mov si, [3F00h]
    dec si
    mov cx, [4530h]
    call tile_to_draw
    mov [6782h], al
    mov [4EBCh], ah
    mov bx, [3F00h]
    shl bx, 1
    mov ax, [bx+25D8h]
    mov [5B58h], ax
    pop si
    retf

neighbor_tile:                  ; the rest of get_tile for another room
    push cs
    call near game+71A5h
    mov [4526h], ax
    mov cx, ax
    mov ax, [452Eh]
    mov bx, [4532h]
    jmp near get_tile.inside
%if ($-$$) > header+0A4E6h
    %error load_tile overlaps the next function
%endif

original_to 0A52Ch              ; load the row below for drawing
load_row_below:
    push bp
    mov bp, sp
    push si
    push di
    mov ax, [4298h]             ; its room, the room to its left and the row
    mov bx, [4EB0h]
    mov cx, [4530h]
    inc cx
    cmp cx, 3
    jne .row
    mov ax, [4E94h]
    mov bx, [4600h]
    xor cx, cx
.row:
    push cx                     ; [bp-6]
    push bx                     ; [bp-8]
    push ax                     ; [bp-0Ah]
    call near select_room
    xor di, di
    xor dl, dl
.next:
    mov bx, [bp-0Ah]
    mov si, di
    mov cx, [bp-6]
    call tile_to_draw
    inc di
    mov bx, di
    shl bx, 1
    mov [bx+5B40h], ax
    cmp di, 9
    jb .next
    mov ax, [bp-8]
    call near select_room
    mov bx, [bp-8]
    mov si, di
    mov cx, [bp-6]
    mov dl, 14h
    call tile_to_draw
    mov [5B40h], ax
    mov ax, [4298h]
    call near select_room
    add sp, 6
    pop di
    pop si
    pop bp
    retf

; ZF=0 if one of the ten tiles from BX on is marked. Clobbers AX, CX, SI, DI.
row_marked:
    push ds
    pop es
    xor ax, ax
    mov si, .marks - game
.next:
    mov di, [cs:si]
    add di, bx
    mov cx, 5
    repe scasw
    jne .done
    inc si
    inc si
    cmp si, .marks - game + 14
    jne .next
.done:
    ret
.marks:
    dw 675Ch, 4260h, 36A8h, 45DEh, 4E18h, 3680h, 60EEh
%if ($-$$) > header+0A5C6h
    %error load_row_below overlaps the next function
%endif

original_to 0B5AFh              ; the figure's image. Keep segment fixup
    dw load_figure - lib        ; was the loader, 81B6h
original_to 0B725h
    dw free_figure - lib        ; was 8C5Ah

original_to 0BBD2h              ; redraw the marked tiles of the room
redraw_room:
    push si
    push di
    push cs
    call near game+0A4E6h       ; load the last column of the room to the left
    mov ax, 1Eh
    push ax
    push cs
    call near game+0C033h
    mov word [4530h], 2
.row:
    mov bx, [4530h]
    shl bx, 1
    mov bx, [bx+2386h]
    call row_marked
    je .row_done
    push bx
    push cs
    call near load_row_below
    pop bx
    mov ax, 3Fh
    imul word [4530h]
    add ax, 41h
    mov [4550h], ax
    sub ax, 3
    mov [4522h], ax
    mov word [3F00h], 0
.tile:
    push bx
    push bx
    push cs
    call near game+0A2DDh
    pop bx
    inc bx
    inc word [3F00h]
    cmp word [3F00h], 10
    jl .tile
.row_done:
    dec word [4530h]
    jns .row

    push word [4298h]           ; the lowest row of the room above
    mov ax, [4E90h]
    mov [4298h], ax
    push cs
    call near game+0A101h
    push cs
    call near game+0A4E6h
    mov word [4530h], 2
    push cs
    call near load_row_below
    xor bx, bx
.above:
    mov [3F00h], bx
    cmp bx, 9                   ; leave the variables of the last tile
    je .load
    cmp byte [bx+4E62h], 0
    je .next
.load:
    push cs
    call near load_tile
    mov word [4522h], -1
    mov word [4550h], 2
    push word [3F00h]
    push cs
    call near game+0A38Dh
.next:
    mov bx, [3F00h]
    inc bx
    cmp bx, 10
    jl .above
    mov [3F00h], bx
    pop word [4298h]
    push cs
    call near game+0A101h
    mov ax, -1
    push ax
    push cs
    call near game+0C033h
    pop di
    pop si
    retf
%if ($-$$) > header+0BC97h
    %error the tile redraw overlaps the next function
%endif

original_to 0BD5Bh              ; add_changed(*rect)
    jmp short add_changed_far
original_to 0BD86h              ; the loader relocates the segment of this call
add_changed_far:
    db 0EAh                     ; jmp far
    dw add_changed - lib
original_to 0BED8h              ; get_room_address(room)
    mov bx, sp
    mov ax, [bx+4]
    call select_room
    retf 2

; AX=room. Point 677Ah and 6178h to its tiles and modifiers, 30 bytes each.
; Room 0 leaves them alone. Clobbers AX, BX and CL.
select_room:
    mov [5B56h], ax
    test ax, ax
    jz .done
    shl ax, 1
    mov bx, ax
    mov cl, 4
    shl bx, cl
    sub bx, ax
    add bx, 5156h
    mov [677Ah], bx
    add bx, 5426h - 5156h
    mov [6178h], bx
.done:
    ret
%if ($-$$) > header+0BF06h
    %error get_room_address overlaps the next function
%endif

original_to 0CC91h
    jmp near poll
original_to 0CCABh              ; retain DOS break/error handlers only
    push es
    push ds
    push cs
    pop ds
    jmp near lib+8Bh
original_to 0CD26h              ; DOS restores 23h and 24h on termination
    retf
original_to 0CE47h              ; no PC game port
    mov ax, -1
    retf 2
original_to 0CF99h              ; CGA driver, figures
    jmp near cga_draw_end
original_to 0CFB3h
    jmp near cga_draw
original_to 0EF97h
    jmp near sprite_rows
original_to 0EFBEh
    jmp near mirror
original_to 0F010h
    jmp near read_dac
original_to 0F070h              ; CGA driver
    jmp near cga_shift
original_to 0F187h              ; all rows of the screen one after another
    nop
    nop
original_to 0F194h
    dw 0
original_to 0F19Ah
    call cga_start
    nop
    nop
original_to 0F38Ah
    jmp near cga_copy
original_to 0F447h
    jmp near cga_copy_end
original_to 0F9F8h
    call cga_mask_start
original_to 0FAA1h
    jmp near cga_mask_end
original_to 0FC08h
    call cga_fill_start
    jmp short $$+header+0FC37h
original_to 0FC67h
    jmp near cga_fill_end
original_to 0FDE5h
    jmp near cga_image
original_to 0FEA4h
    jmp near cga_image_end
original_to 107CCh
    mov al, 3
    nop

; Reuse the unused video drivers for our code and data.
original_to 10F00h
video: db 5                     ; the game's number of its video driver, 1 for CGA
bios_mode: db 13h               ; 4 for CGA
old_tick: dd 0
old_wait: dd 0
game_ds: dw 0
fraction: dw 0
last_pit: dw 0
rows: dw 0                      ; rows of the blit in progress, 0 if clipped
lost: db 0                      ; the picture on the display is incomplete
lost_since: dw 0                ; 60 Hz clock at the first failure

; The first call of the game. Reserve memory before the C heap expands. DOS
; releases it at exit.
allocate:                           ; (switch)
    mov [cs:game_ds-lib], ds
    jmp near choose_video           ; to vga_allocate or cga_allocate
no_memory:
    mov dx, ram_error-lib
    jmp short fail
ram_error: db 'Prince needs more RAM.',13,10,'$'
video_error: db 'Prince needs Smart IO graphics.',13,10,'$'
fail:
    push ds
    push cs
    pop ds
    mov ah, 9
    int 21h
    pop ds
    jmp near lib+0E24h          ; exit(1) through the game CRT

video_mode:                         ; (switch)
    mov al, [cs:video-lib]
    cbw
    retf 2

; Leave IRQ0, IRQ1 and the PIT mode with the ROM. BIOS ticks are 55 ms
; apart, too coarse for the 83 ms frames. Advance the game's 60 Hz
; counters by elapsed PIT clocks, on each tick and while it waits.
start_timer:
    mov word [34C4h], 60
    push es
    mov ax, 351Ch
    int 21h
    mov [cs:old_tick-lib], bx
    mov [cs:old_tick-lib+2], es
    mov ax, 3500h | wait_vector
    int 21h
    mov [cs:old_wait-lib], bx
    mov [cs:old_wait-lib+2], es
    pop es
    push ds
    push cs
    pop ds
    call read_pit
    mov [last_pit-lib], ax
    mov dx, tick-lib
    mov ax, 251Ch
    int 21h
    mov dx, wait_tick-lib
    mov ax, 2500h | wait_vector
    int 21h
    pop ds
    retf 2
stop_timer:
    push ds
    lds dx, [cs:old_tick-lib]
    mov ax, 251Ch
    int 21h
    lds dx, [cs:old_wait-lib]
    mov ax, 2500h | wait_vector
    int 21h
    pop ds
    retf

; AX = counter 0, which runs down through 65536 between BIOS ticks.
read_pit:
    pushf
    cli
    mov al, 0
    out 43h, al
    in al, 40h
    mov ah, al
    in al, 40h
    xchg al, ah
    popf
    ret

; INT 1Ch. The counter has wrapped exactly once since the last tick.
tick:
    push ds
    push ax
    push bx
    push dx
    call read_pit
    mov bx, ax
    xchg ax, [cs:last_pit-lib]
    mov dx, 1
    sub ax, bx
    sbb dx, 0
    call advance
    pop dx
    pop bx
    pop ax
    pop ds
    jmp far [cs:old_tick-lib]

; The frame wait. Return the counter it polls in AX.
wait_tick:
    push bx
    push dx
    push ds
    call read_pit
    mov bx, ax
    mov ax, [cs:last_pit-lib]
    sub ax, bx
    jbe .pending                    ; wrapped, the pending tick adds the rest
    mov [cs:last_pit-lib], bx
    xor dx, dx
    call advance
.pending:
    mov ds, [cs:game_ds-lib]
    mov ax, [34C8h]
    pop ds
    pop dx
    pop bx
    iret

; DX:AX elapsed PIT clocks. Clobbers AX, BX, DX and DS. IF=0.
advance:
    mov ds, [cs:game_ds-lib]
    add ax, [cs:fraction-lib]
    adc dx, 0
    mov bx, pit_per_tick
    div bx
    mov [cs:fraction-lib], dx
    test ax, ax
    jz .done
    add [34CEh], ax
    adc word [34D0h], 0
    mov bx, 8
.next:
    sub [bx+34C4h], ax
    jnc .ok
    mov word [bx+34C4h], 0
.ok:
    sub bx, 2
    jnz .next
.done:
    ret

; Maintain the game's original keyboard state as well as its event
; stream. A short press between samples counts for one poll.
poll:
    push cx
    mov ah, 80h
    int 16h
    mov bl, al
    jnc .linked
    xor bl, bl                      ; no longer in a graphics mode
    call display_lost
.linked:
    cmp byte [cs:lost-lib], 0
    je .connected
    call restore_display
    jc .quit
.connected:
    ; The BIOS sends a poll, settles for three calls and samples the reply
    ; on the next one. An unfinished poll ends with the next picture.
    mov cx, 6
    cmp byte [cs:video-lib], 5
    je .peek
    call cga_action
.peek:
    mov ah, 1
    int 16h
    jnz .take
    loop .peek
    xor ax, ax
    jmp short .apply
.take:
    xor ah, ah
    int 16h
    cmp ah, 44h
    je .quit
    cmp ah, 4Dh
    jne .left
    or bl, 1
.left:
    cmp ah, 4Bh
    jne .down
    or bl, 2
.down:
    cmp ah, 50h
    jne .up
    or bl, 4
.up:
    cmp ah, 48h
    jne .action
    or bl, 8
.action:
    cmp ah, 3Bh
    jne .ascii
    or bl, 16
.ascii:
    test al, al
    jz .apply
    xor ah, ah
.apply:
%imacro held 1
    shr bl, 1
    sbb bh, bh
    neg bh
    mov [keys+%1], bh
%endmacro
    held 4Dh
    held 4Bh
    held 50h
    held 48h
    held 2Ah
    pop cx
    retf
.quit:
    mov ax, 11h                 ; game's normal Ctrl+Q cleanup
    pop cx
    retf

; The game copies whole areas around everything that moves. Narrow a copy to
; the display down to the rows between the first and the last change. Frame
; as in copy_rows. ZF=1 if nothing differs.
trim_rows:
    mov bx, [bp-16h]
    mov si, [bp-1Ah]
    mov di, [bp-2]
    mov ax, [bp-1Ch]
    sub ax, bx
    mov dx, [bp-4]
    sub dx, bx
    push bp
    mov bp, [bp-18h]
    shr bx, 1
    jc .top_odd
.top:
    mov cx, bx
    repe cmpsw
    jne .first
    add si, ax
    add di, dx
    dec bp
    jnz .top
.same:
    pop bp
    ret
.top_odd:
    cmpsb
    jne .first
    mov cx, bx                      ; may be zero, ZF=1 stays then
    repe cmpsw
    jne .first
    add si, ax
    add di, dx
    dec bp
    jnz .top_odd
    jmp short .same
.first:
    mov cx, bp
    pop bp
    mov ax, [bp-18h]
    sub ax, cx
    jz .below
    mov [bp-18h], cx
    call row_offsets
    add [bp-1Ah], ax
    add [bp-2], dx
    mov cx, [bp-18h]
.below:
    dec cx                          ; from the last row back to this one
    jz .done
    mov ax, cx
    call row_offsets
    mov si, [bp-1Ah]
    add si, ax
    mov di, [bp-2]
    add di, dx
    mov cx, [bp-16h]
    mov ax, [bp-1Ch]
    add ax, cx
    mov dx, [bp-4]
    add dx, cx
    push bp
    mov bp, [bp-18h]
    shr cx, 1
    jc .bottom_odd
.bottom:
    mov cx, bx
    repe cmpsw
    jne .last
    sub si, ax
    sub di, dx
    dec bp
    jmp short .bottom
.bottom_odd:
    cmpsb
    jne .last
    mov cx, bx
    repe cmpsw
    jne .last
    sub si, ax
    sub di, dx
    dec bp
    jmp short .bottom_odd
.last:
    mov cx, bp
    pop bp
    mov [bp-18h], cx
.done:
    or cx, 1                        ; ZF=0, at least the first row
    ret

; AX rows, below 256. Return their bytes in the source in AX and in the
; destination in DX. Clobbers nothing else.
row_offsets:
    mov dx, [bp-4]
    cmp dx, 320
    jne .multiply
    cmp dx, [bp-1Ch]
    jne .multiply
    mov ah, al                      ; 256 + 64
    xor al, al
    mov dx, ax
    shr dx, 1
    shr dx, 1
    add ax, dx
    mov dx, ax
    ret
.multiply:
    push ax
    mul dx
    pop dx
    push ax
    mov ax, dx
    mul word [bp-1Ch]
    pop dx
    ret

move_rows:                          ; BX=width, CX=rows
    push bp
    mov bp, cx
    shr bx, 1
    jc .odd
.even:
    mov cx, bx
    rep movsw
    add si, ax
    add di, dx
    dec bp
    jnz .even
    pop bp
    ret
.odd:
    mov cx, bx
    rep movsw
    movsb
    add si, ax
    add di, dx
    dec bp
    jnz .odd
    pop bp
    ret

; Remember when the picture became incomplete. Clobbers AX.
display_lost:
    cmp byte [cs:lost-lib], 0
    jne .done
    mov byte [cs:lost-lib], 1
    push ds
    mov ds, [cs:game_ds-lib]
    mov ax, [34CEh]
    pop ds
    mov [cs:lost_since-lib], ax
.done:
    ret

; Called for every keyboard poll while the picture is incomplete. The BIOS
; looks for the module in INT 16h. The mode succeeds once it is back and
; clears its page and palette. CF=1 when it stays away for too long.
restore_display:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push es
    push bp
    mov ah, 0Fh
    int 10h
    cmp al, [cs:bios_mode-lib]
    je .send                        ; only a rectangle was refused
    xor ah, ah
    mov al, [cs:bios_mode-lib]
    int 10h
    jc .absent
.send:
    push word [cs:lost_since-lib]
    mov byte [cs:lost-lib], 0
    cmp byte [cs:video-lib], 5
    jne .cga
    call vga_send_screen
    jmp short .sent
.cga:
    call cga_send_screen
.sent:
    pop word [cs:lost_since-lib]    ; a new failure does not extend the limit
    cmp byte [cs:lost-lib], 0
    je .done                        ; CF clear
.absent:
    push ds
    mov ds, [cs:game_ds-lib]
    mov ax, [34CEh]
    pop ds
    sub ax, [cs:lost_since-lib]
    cmp ax, lost_limit
    cmc
.done:
    pop bp
    pop es
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    ret

; Join a rectangle (top, left, bottom, right) with the first one in the list
; that touches it, or append it.
add_changed:
    push bp
    mov bp, sp
    push si
    push di
    mov si, [bp+6]
    mov dx, [4F6Eh]
    mov cl, 3
    shl dx, cl
    mov di, 4F8Ah
    add dx, di
    mov bx, [si+2]
    dec bx
    mov cx, [si+6]
    inc cx
    cmp bx, cx
    jge .append
    jmp short .check
.next:
    add di, 8
.check:
    cmp di, dx
    jae .append
    cmp bx, [di+6]
    jge .next
    mov ax, [di+2]
    cmp ax, cx
    jge .next
    cmp ax, [di+6]
    jge .next
    mov ax, [si]
    dec ax
    cmp ax, [di+4]
    jge .next
    push bx
    mov bx, [si+4]
    inc bx
    cmp ax, bx
    jge .apart
    mov ax, [di]
    cmp ax, bx
.apart:
    pop bx
    jge .next
    cmp ax, [di+4]
    jge .next

    cmp ax, [si]                    ; the union of both
    jle .top
    mov ax, [si]
    mov [di], ax
.top:
    mov ax, [si+2]
    cmp ax, [di+2]
    jge .left
    mov [di+2], ax
.left:
    mov ax, [si+4]
    cmp ax, [di+4]
    jle .bottom
    mov [di+4], ax
.bottom:
    mov ax, [si+6]
    cmp ax, [di+6]
    jle .done
    mov [di+6], ax
.done:
    pop di
    pop si
    pop bp
    retf 2
.append:
    cmp word [4F6Eh], 1Eh
    jge .full
    inc word [4F6Eh]
    mov di, dx
    push ds
    pop es
    movsw
    movsw
    movsw
    movsw
    jmp short .done
.full:                              ; the original stops with a message
    pop di
    pop si
    sub sp, 0Eh
    push word [bp+4]
    mov ax, 0BDC1h
    push ax
    retf

%include "../vga.inc"
%if ($-$$) > header+129DEh
    %error adapter overlaps the VGA driver
%endif

original_to 12A46h
    mov ax, 13h
    int 10h
    jnc .ready
    mov dx, video_error-lib
    jmp near fail
.ready:
    jmp near clear_screen
original_to 12BDBh
    jmp near copy_rows
original_to 12C1Ah
    jmp near copy_end
original_to 12E86h
    jmp near mask_end
original_to 12E94h
    call mask_start
original_to 12F6Ah
    jmp near fill_end
original_to 12FA9h
    call fill_start
original_to 1306Fh
    jmp near sprite_end
original_to 1307Dh
    call sprite_start
original_to 130CDh
    jmp near blit_rows
original_to 1311Dh
    jmp near or_rows
original_to 136ECh              ; PC speaker would take over PIT/IRQ0
    xor ax, ax
    ret 8
original_to 13FEAh              ; no joystick buttons
    xor ax, ax
    retf
original_to 13FF6h
    jmp near start_timer
original_to 140A7h
    jmp near stop_timer
original_to 142AFh
    jmp near run_end
original_to 146A3h
    jmp near linear_end
original_to 1476Eh
    jmp near column_end
original_to 147CFh
    jmp near write_dac
original_to 14825h
    jmp near write_color
original_to 14856h              ; no VGA retrace status port
    retf
original_to 14F0Ah
    jmp near load_image

; Which video mode to start in. A switch comes first, then CONFIG.DAT, as in the
; original. CGA is the only alternative, all other modes get VGA. The cache of
; VGA mode replaces this code later.
original_to 188EEh
choose_video:
    cld
    mov si, .switches - lib
.next:
    cs lodsw
    test ax, ax
    jz .config
    push ax
    push cs
    call near lib+0E52h             ; AX=0 if it is not there
    test ax, ax
    jz .next
    cmp word [cs:si-2], 3FFh
    je cga_allocate
.vga:
    jmp near vga_allocate
.config:
    mov dx, 7Bh                     ; its name
    mov ax, 3D00h
    int 21h
    jc .vga
    mov bx, ax
    push ax
    mov dx, sp                      ; DS=SS
    mov cx, 2
    mov ah, 3Fh
    int 21h
    mov ah, 3Eh
    int 21h
    pop ax
    cmp ax, 1
    jne .vga
    jmp short cga_allocate
.switches: dw 3EEh, 3F3h, 3F7h, 3FBh, 3FFh, 403h, 407h, 0 ; mcga vga tga ega cga hga herc

%include "../cga.inc"

incbin "PRINCE.EXE", ($-$$)
