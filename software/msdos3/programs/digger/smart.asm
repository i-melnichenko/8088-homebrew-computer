; Board-specific build of the supplied 57,412-byte Windmill DOS binary.
; The image builder checks its SHA-256 before NASM runs. Offsets below
; include the PSP. Keep the original program's code/data addresses fixed.
BITS 16
CPU 8086
ORG 100h

%macro original_to 1
    incbin "DIGGER.COM", ($-$$), (%1 - 100h - ($-$$))
%endmacro

; The picture is in conventional RAM, two bits per pixel. Unlike in a CGA
; card its rows follow one another. The title is unpacked behind it.
ROW         equ 80
ROWS        equ 200
PAGE_SEG    equ 1900h           ; above the entire game stack segment
TITLE_SEG   equ PAGE_SEG + 400h
END_SEG     equ TITLE_SEG + 400h

; One step of the game, which the original filled up with idle loops. Everything
; moves by a fixed distance per step, so a shorter one makes the game faster.
FRAME       equ 1193182 / 8     ; PIT clocks
LOST_LIMIT  equ 182             ; ticks, give up after ten seconds without a display

SCORES      equ 0046h           ; original sector buffer in game DS
SCAN        equ 064Bh
HELD_DIR    equ 064Ch
HELD_FIRE   equ 0654h
DELAY       equ 023Fh
PIXEL       equ 04F0h           ; offset of a pixel in the page
DISPATCH    equ 0D95h           ; game's scan-code dispatcher
DRAW        equ 3D4Eh

; The game's sprites, a word for each of 0..15. Number 16 is a piece of the
; background. Widths are in bytes. The arrays from NEXT_IMAGE on describe the
; next picture of a sprite. It never sets the borders for collisions.
FLAGGED     equ 03C2h           ; bits of the sprites to draw again
ENABLED     equ 0406h
IMAGE       equ 0426h
MASK        equ 0448h
SAVED       equ 046Ah           ; buffer for the background
SPRITE_X    equ 048Ah
SPRITE_Y    equ 04ACh
WIDE        equ 04CEh
HIGH        equ 04F0h
NEXT_IMAGE  equ 0552h
NEXT_MASK   equ 0572h
NEXT_X      equ 0592h           ; of the one that moves
NEXT_Y      equ 0594h
NEXT_WIDE   equ 0596h
NEXT_HIGH   equ 05B6h
INK         equ 0616h           ; color of a character in all pixels
ORDER       equ 0618h           ; address of the sprite numbers, back to front

    jmp near startup
    nop
original_to 0113h
    mov bx, 0FFF0h
    jmp 0127h
original_to 029Dh
    jmp load_scores
original_to 02C7h
    jmp save_scores
original_to 0305h               ; never claim IRQ0 or overwrite INT 60h
    ret
original_to 0336h
    ret
original_to 03C1h               ; replace hardware probe and BDA edits
    jmp enter_graphics
original_to 046Bh
    jmp fill_page
original_to 0482h
    mov bh, 1
    jmp set_color
original_to 0490h
    mov bh, 0
    jmp set_color
original_to PIXEL               ; (BX=x, CX=y), keeps both
    mov al, ROW
    mul cl
    push bx
    shr bx, 1
    shr bx, 1
    add ax, bx
    mov di, ax
    pop bx
    ret
original_to 052Ah
    call page_segment
original_to 053Eh
    call page_segment
original_to 079Ah
    call save_flagged
    call draw_flagged
original_to 0856h
    jmp place_sprite
original_to 08A5h
    jmp remove_sprite
original_to 08B8h
    jmp move_sprite
original_to 0953h
    jmp uncover
original_to 0B3Fh
    jmp draw_character
original_to 0C14h
    jmp draw_sprite
original_to 0CDCh               ; joystick
    ret
original_to 0D27h               ; no XT keyboard controller or IRQ1
    ret
original_to 0D50h
    ret
original_to 10C7h
    call title_segment
original_to 10FDh
    jmp title_unpacked
original_to 55C7h
    jmp page_byte
original_to 59B5h
    jmp any_emerald
original_to 5A6Bh               ; skip joystick detection
    mov word [040ACh], 0
original_to 5A7Eh
    jmp 05AD5h
original_to 5BA0h               ; title screen poll
    call frame_scan
original_to 6540h               ; CGA palette busy loop during initials
    jmp initials_step
original_to 65DBh
    call read_scan
original_to 660Fh
    call read_scan
original_to 706Dh               ; speaker timing calibration
    ret
original_to 71E7h               ; level-complete tune waits on private IRQ0
    jmp present
original_to 7BE7h               ; speaker and PIT setup
    ret
original_to 7DDAh
    ret
original_to 7E11h
    ret
original_to 81AFh               ; the BIOS draws the introduction on the display
    times 3 nop                 ; only, do not send the empty page over it
original_to 82D5h               ; clear BIOS teletype introduction
    call title
original_to 8797h
    call player_label
original_to 87BDh
    call player_label
original_to 87E3h
    call player_label
original_to 8828h               ; beginning of a playable frame
    call frame
    nop
    nop
original_to 8851h               ; idle loops, fewer after more drawing
    jmp 0887Ch
original_to 88BDh               ; end-of-life animation
    call animation
original_to 88CEh               ; its idle loops use up the count of passes
    mov word [bp+4], 0
    jmp 088A0h
original_to 8BA7h               ; pause, wait for a fresh key
    call pause_game
    jmp 08BCBh
original_to 8DD5h               ; generic PC port I/O helpers
    xor ax, ax
    ret
original_to 8DE0h
    ret
original_to 100h + 57412

; Leave the end of the C data area and the DOS initial stack clear.
times 0F000h - 100h - ($-$$) db 0
startup:
    cld
    mov ax, cs
    add ax, END_SEG
    jc .small
    cmp ax, [2]                 ; PSP end of allocation, in paragraphs
    ja .small
    mov ax, cs
    add ax, PAGE_SEG
    mov [page], ax
    mov es, ax
    xor ax, ax
    xor di, di
    mov cx, 2000h
    rep stosw
    push cs
    pop es
    cli
    mov ax, 08E60h
    jmp 0104h
.small:
    mov dx, need_ram
    jmp error

page_segment:
    mov ax, [cs:page]
    ret
title_segment:
    mov ax, [cs:page]
    add ax, TITLE_SEG - PAGE_SEG
    ret

enter_graphics:
    mov ax, 4
    int 10h
    jc video_error
    mov word [cs:palette], 1001h    ; both colors that the mode begins with
    mov ax, 0FFFFh
    ret

title:
    call enter_graphics
    mov bx, 0100h
    call send_color
    jmp 071AEh

video_error:
    mov ax, 3
    int 10h
    mov dx, need_video
error:
    push cs
    pop ds
    mov ah, 9
    int 21h
    mov ax, 4C01h
    int 21h
quit:
    mov ax, 3
    int 10h
    mov ax, 4C00h
    int 21h

; The end of two C functions with the color as argument. Remember both colors,
; a display that comes back has lost them. BH=0 for the background.
set_color:
    mov bl, [bp+4]
    pop bp
send_color:
    test bh, bh
    jz .background
    mov [cs:palette], bl
    jmp short .send
.background:
    mov [cs:background], bl
.send:
    mov ah, 0Bh
    int 10h
    ret

; The game writes to the page only in the routines below, and the line on the
; title. Each remembers its area until the next picture: first byte in a row and
; first row in DL and DH, their ends in CL and CH. Join it with one that it
; touches. Clobbers AX and SI.
MAX_AREAS equ 16
add_area:
    cmp ch, ROWS                    ; tunnels reach one row below the picture
    jbe .inside
    mov ch, ROWS
.inside:
    mov si, areas
.next:
    cmp si, [cs:areas_end]
    je .append
    mov ax, [cs:si]
    cmp cl, al
    jb .other
    cmp ch, ah
    jb .other
    cmp dl, [cs:si+2]
    ja .other
    cmp dh, [cs:si+3]
    ja .other
.join:
    cmp dl, al
    jae .left
    mov [cs:si], dl
.left:
    cmp dh, ah
    jae .top
    mov [cs:si+1], dh
.top:
    cmp cl, [cs:si+2]
    jbe .right
    mov [cs:si+2], cl
.right:
    cmp ch, [cs:si+3]
    jbe .done
    mov [cs:si+3], ch
.done:
    ret
.other:
    add si, 4
    jmp .next
.append:
    cmp si, areas + 4 * MAX_AREAS
    je .full
    mov [cs:si], dx
    mov [cs:si+2], cx
    add word [cs:areas_end], 4
    ret
.full:
    sub si, 4
    mov ax, [cs:si]
    jmp .join

whole_page:
    mov word [cs:areas], 0
    mov word [cs:areas+2], (ROWS << 8) | ROW
    mov word [cs:areas_end], areas + 4
    ret

fill_page:                          ; with DX, original loop on B800h
    push es
    mov es, [cs:page]
    mov ax, dx
    xor di, di
    mov cx, 2000h
    rep stosw
    pop es
    jmp whole_page

; The title is stored in the order of CGA memory, even rows first.
title_unpacked:
    push ds
    push es
    pop ds
    mov es, [cs:page]
    xor si, si
    xor di, di
    mov dx, ROWS / 2
.rows:
    mov cx, ROW / 2
    rep movsw
    add si, 2000h - ROW
    mov cx, ROW / 2
    rep movsw
    sub si, 2000h
    dec dx
    jnz .rows
    pop ds
    call whole_page
    pop bp
    pop es
    ret

page_byte:                          ; (x, y), fireballs look for walls
    mov bx, sp
    mov cx, [bx+4]
    mov bx, [bx+2]
    call PIXEL
    push ds
    mov ds, [cs:page]
    mov al, [di]
    pop ds
    xor ah, ah
    ret

; AX=0 if the player has collected everything. The original counted, but both
; callers only want to know this.
any_emerald:
    mov dl, [040A0h]                ; bit of the player
    mov dh, dl
    mov si, 0400Ah
    mov cx, 15 * 10 / 2
.next:
    lodsw
    test ax, dx
    loopz .next
    mov ax, 0
    jz .done
    inc ax
.done:
    ret

; Sprites. BX is twice the number. The game calls these through its C functions
; and expects a bit for each sprite that touches the new place in AX.
;
; Move sprite BX to NEXT_X and NEXT_Y and take its next picture.
move_sprite:
    mov cx, [bx+SPRITE_X]           ; most have nothing near both places
    mov dx, [NEXT_X]
    cmp cx, dx
    jle .left
    xchg cx, dx
.left:
    add dx, 16                      ; no sprite is wider
    mov bp, [bx+SPRITE_Y]
    mov di, [NEXT_Y]
    cmp bp, di
    jle .top
    xchg bp, di
.top:
    add di, 16                      ; or higher
    mov si, bx
    call touching
    push ax
    test ax, ax
    jz .flagged
    pop ax
    call sprite_box
    call touching
    push ax
    mov cx, [NEXT_X]
    mov bp, [NEXT_Y]
    mov dx, [bx+NEXT_WIDE]
    mov di, [bx+NEXT_HIGH]
    call box_end
    call touching
    pop cx
    push ax
    or ax, cx
.flagged:
    call flag_groups
    or ax, [cs:bx+number_bit]
    mov [FLAGGED], ax
    push bx
    call erase_flagged
    pop bx
    mov ax, [NEXT_X]
    mov [bx+SPRITE_X], ax
    mov ax, [NEXT_Y]
    mov [bx+SPRITE_Y], ax
    call next_picture
    call save_sprite
    call draw_flagged
    pop ax
    ret

; Show sprite BX at SPRITE_X and SPRITE_Y.
place_sprite:
    call next_picture
    call touch_sprite
    push ax
    call flag_groups
    mov [FLAGGED], ax
    push bx
    call erase_flagged
    pop bx
    mov word [bx+ENABLED], 0FFFFh
    mov ax, [cs:bx+number_bit]
    or [FLAGGED], ax
    call save_sprite
    call draw_flagged
    pop ax
    ret

remove_sprite:
    call erase_sprite
    mov word [bx+ENABLED], 0
    call touch_sprite
    call flag_groups
    mov [FLAGGED], ax
    jmp draw_flagged

; Take away the sprites on a piece of background that is about to change.
uncover:
    call touch_sprite
    call flag_groups
    mov [FLAGGED], ax

erase_flagged:
    mov cx, erase_sprite
    jmp short each_flagged
save_flagged:
    mov cx, save_sprite
each_flagged:                       ; call CX in the order of the numbers
    mov ax, [FLAGGED]
    xor bx, bx
.next:
    shr ax, 1
    jnc .skip
    push ax
    push bx
    push cx
    call cx
    pop cx
    pop bx
    pop ax
.skip:
    inc bx
    inc bx
    test ax, ax                     ; keeps ZF from the last bit
    jnz .next
    ret

draw_flagged:
    mov ax, [FLAGGED]
    mov si, [ORDER]
    mov cx, 16
.next:
    mov bx, [si]
    shl bx, 1
    test ax, [cs:bx+number_bit]
    jz .skip
    push ax
    push cx
    push si
    call draw_sprite
    pop si
    pop cx
    pop ax
    xor ax, [cs:bx+number_bit]
    jz .done
.skip:
    inc si
    inc si
    loop .next
.done:
    ret

next_picture:
    mov ax, [bx+NEXT_IMAGE]
    mov [bx+IMAGE], ax
    mov ax, [bx+NEXT_MASK]
    mov [bx+MASK], ax
    mov ax, [bx+NEXT_WIDE]
    mov [bx+WIDE], ax
    mov ax, [bx+NEXT_HIGH]
    mov [bx+HIGH], ax
    ret

; Extend the set of sprites in AX to all that these touch, and so on. Keeps BX.
flag_groups:
    test ax, ax
    jz .none
    push bx
    push ax                         ; all found
    push ax                         ; still to look at
.next:
    pop ax
    test ax, ax
    jz .done
    xor bx, bx
    mov cx, 1
.lowest:
    test ax, cx
    jnz .found
    inc bx
    inc bx
    shl cx, 1
    jmp .lowest
.found:
    xor ax, cx
    push ax
    call touch_sprite
    pop cx
    pop dx
    not dx
    and ax, dx                      ; new ones
    not dx
    or dx, ax
    or ax, cx
    push dx
    push ax
    jmp .next
.done:
    pop ax
    pop bx
.none:
    ret

; Edges of sprite BX: left and right in CX and DX, top and bottom in BP and DI,
; the last two past the sprite. SI=BX.
sprite_box:
    mov cx, [bx+SPRITE_X]
    mov bp, [bx+SPRITE_Y]
    mov dx, [bx+WIDE]
    mov di, [bx+HIGH]
box_end:
    shl dx, 1
    shl dx, 1
    add dx, cx
    add di, bp
    mov si, bx
    ret

; AX=visible sprites that touch this box, without number SI. Keeps all others.
touch_sprite:
    call sprite_box
touching:
    push bx
    xor ax, ax
    push ax
    mov bx, 2 * 15
.next:
    cmp word [bx+ENABLED], 0
    je .other
    mov ax, [bx+SPRITE_X]
    cmp ax, dx
    jge .other
    mov ax, [bx+WIDE]
    shl ax, 1
    shl ax, 1
    add ax, [bx+SPRITE_X]
    cmp ax, cx
    jle .other
    mov ax, [bx+SPRITE_Y]
    cmp ax, di
    jge .other
    add ax, [bx+HIGH]
    cmp ax, bp
    jle .other
    cmp bx, si
    je .other
    pop ax
    or ax, [cs:bx+number_bit]
    push ax
.other:
    dec bx
    dec bx
    jns .next
    pop ax
    pop bx
    ret

; DI=offset of sprite BX in the page, AX=its width, DX=its height. SI is lost.
locate:
    mov cx, [bx+SPRITE_Y]
    push bx
    mov bx, [bx+SPRITE_X]
    call PIXEL
    shr bx, 1
    shr bx, 1
    mov dx, bx
    pop bx
    mov dh, cl
    mov cx, dx
    add cl, [bx+WIDE]
    add ch, [bx+HIGH]
    ret

; Put the background of sprite BX back. Keeps BX.
erase_sprite:
    push es
    call locate
    call add_area
    mov si, [bx+SAVED]
    mov es, [cs:page]
    mov ax, [bx+WIDE]
    mov bp, ROW
    sub bp, ax                      ; between rows of the page
    mov dx, [bx+HIGH]
.row:
    mov cx, ax
    shr cx, 1
    rep movsw
    add di, bp
    dec dx
    jnz .row
    pop es
    ret

; Copy it from the page. Sprites are 2 or 4 bytes wide. Keeps BX.
save_sprite:
    push ds
    push es
    push ds
    pop es
    call locate
    mov si, di
    mov di, [bx+SAVED]
    mov ax, [bx+WIDE]
    mov bp, ROW
    sub bp, ax
    mov dx, [bx+HIGH]
    mov ds, [cs:page]
.row:
    mov cx, ax
    shr cx, 1
    rep movsw
    add si, bp
    dec dx
    jnz .row
    pop es
    pop ds
    ret

; Draw sprite BX or a piece of background, 2 to 6 bytes wide. Keeps BX.
draw_sprite:
    push es
    push bx
    call locate
    call add_area
    mov es, [cs:page]
    mov si, [bx+IMAGE]
    mov dx, [bx+HIGH]
    mov ax, [bx+WIDE]
    mov bp, ROW
    sub bp, ax
    shr ax, 1
    rcl ah, 1                       ; the ground is made of pieces of 5 bytes
    mov cx, ax
    mov bx, [bx+MASK]
    sub bx, si
.row:
    push cx
    xor ch, ch
.word:
    mov ax, [es:di]
    and ax, [bx+si]
    or ax, [si]
    inc si
    inc si
    stosw
    loop .word
    pop cx
    test ch, ch
    jz .even
    mov al, [es:di]
    and al, [bx+si]
    or al, [si]
    inc si
    stosb
.even:
    add di, bp
    dec dx
    jnz .row
    pop bx
    pop es
    ret

; A character of 12 pixels, three bytes, over the background.
draw_character:
    push es
    call locate
    call add_area
    mov es, [cs:page]
    mov si, [bx+IMAGE]
    mov cx, [bx+HIGH]
    mov ah, [INK]
.row:
%rep 3
    lodsb
    and al, ah
    stosb
%endrep
    add di, ROW - 3
    loop .row
    pop es
    ret

; Send the areas that have changed since the last picture. Keeps all registers.
; Without a display the game stands still until the BIOS has found it again.
present:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push ds
    push es
.again:
    mov ah, 0Fh
    int 10h
    cmp al, 4
    jne .lost
    mov ds, [cs:page]
    mov si, areas
.next:
    cmp si, [cs:areas_end]
    je .sent
    mov cx, [cs:si+2]
    mov dx, [cs:si]
    sub cx, dx
    push si
    mov bl, ch
    xor bh, bh                      ; rows
    xor ch, ch                      ; bytes in a row
    mov al, ROW
    mul dh
    xor dh, dh
    add dx, ax
    mov si, dx
    mov di, ROW
    mov ah, 81h
    int 10h
    pop si
    jc .lost
    add si, 4
    jmp .next
.sent:
    mov word [cs:areas_end], areas
    pop es
    pop ds
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    ret
.lost:
    call whole_page
    call clock
    mov di, dx
.wait:
    mov ah, 1                       ; the BIOS looks for the module here
    int 16h
    call clock
    sub dx, di
    cmp dx, LOST_LIMIT
    jae .absent
    mov ax, 4
    int 10h
    jc .wait
    mov bh, 1
    mov bl, [cs:palette]
    call send_color
    mov bh, 0
    mov bl, [cs:background]
    call send_color
    jmp .again
.absent:
    jmp video_error

; Time in PIT clocks, BIOS ticks in DX and the part of a tick in AX. The
; counter runs down through 65536 between ticks. Clobbers nothing else.
clock:
    push ds
    mov ax, 40h
    mov ds, ax
.again:
    mov dx, [6Ch]
    mov al, 0
    out 43h, al
    in al, 40h
    mov ah, al
    in al, 40h
    xchg al, ah
    cmp dx, [6Ch]
    jne .again
    neg ax
    pop ds
    ret

; Wait until a step has passed since the last one. A late step shortens the
; next ones, unless it was later than that.
wait_frame:
    mov ah, 1                       ; collect keys meanwhile
    int 16h
    call clock
    mov bx, ax
    mov cx, dx
    sub ax, [cs:last_frame]
    sbb dx, [cs:last_frame+2]
    cmp dx, FRAME >> 16
    jb wait_frame
    ja .late
    cmp ax, FRAME & 0FFFFh
    jb wait_frame
.late:
    cmp dx, 2 * FRAME >> 16
    jae .now
    mov bx, FRAME & 0FFFFh
    mov cx, FRAME >> 16
    add bx, [cs:last_frame]
    adc cx, [cs:last_frame+2]
.now:
    mov [cs:last_frame], bx
    mov [cs:last_frame+2], cx
    ret

player_label:
    call present
    jmp DELAY
initials_step:                      ; as long as the original on a PC
    call present
    mov ax, 10
    push ax
    call DELAY
    pop ax
    ret
animation:
    call present
    call wait_frame
    jmp DRAW
frame:
    call present
    call wait_frame
    ; Keep short taps from the BIOS queue, plus live steering while the
    ; BLE key is held. Digger numbers directions counterclockwise in 45° steps.
.key:
    call read_scan
    jz .held
    cmp al, 39h                     ; the pause comes right after this frame
    jne .key
.held:
    mov ah, 80h
    int 16h
    jnc .linked
    xor ax, ax                      ; the next picture restores the display
.linked:
    mov bx, ax
    and bx, 10h
    mov [HELD_FIRE], bx
    mov bx, 0FFFFh
    test al, 1
    jz .left
    xor bx, bx
.left:
    test al, 2
    jz .down
    mov bx, 4
.down:
    test al, 4
    jz .up
    mov bx, 6
.up:
    test al, 8
    jz .direction
    mov bx, 2
.direction:
    mov [HELD_DIR], bx
    mov cl, 3
    mov ax, [05006h]
    ret
frame_scan:
    call present
; Take one key. AL=the last scan code. ZF=1 if there was no key.
read_scan:
    mov ah, 2                       ; collects all that Smart IO holds
    int 16h
    mov ah, 1
    int 16h
    jz .empty
    xor ah, ah
    int 16h
    cmp ah, 44h                 ; F10 back to COMMAND.COM
    je .quit
    mov al, ah
    or al, al
    jnz .scan
    mov al, 1Ch                 ; unrecognised ASCII still starts the game
.scan:
    mov [SCAN], al
    push ax
    call DISPATCH
    pop ax
    ; BIOS delivers presses only. Synthesize the break after the game's
    ; direction/fire latch has captured the make. Preserve the last make.
    push ax
    or al, 80h
    mov [SCAN], al
    call DISPATCH
    pop ax
    mov [SCAN], al
    or al, al
    ret
.empty:
    mov al, [SCAN]
    ret
.quit:
    jmp quit
pause_game:
    mov byte [SCAN], 0
.wait:
    call frame_scan
    test al, al
    jz .wait
    ret

; The boot-disk routines use cylinder 39 directly. Never issue those
; sector requests on a FAT volume. Keep the game's 512-byte record.
load_scores:
    mov ax, 3D00h
    call open_scores
    jc .empty
    mov ah, 3Fh
    call transfer_scores
    jnc .done
.empty:
    mov byte [SCORES], 0
.done:
    ret
save_scores:
    mov ah, 3Ch
    xor cx, cx
    call open_scores
    jc .done
    mov ah, 40h
    call transfer_scores
.done:
    ret
open_scores:
    push ds
    push cs
    pop ds
    mov dx, filename
    int 21h
    pop ds
    mov bx, ax
    ret
transfer_scores:
    mov dx, SCORES
    mov cx, 512
    int 21h
    jc .close
    cmp ax, 512
.close:
    pushf
    mov ah, 3Eh
    int 21h
    popf
    ret

page dw 0
last_frame dd 0
palette db 0                        ; these two together
background db 0
areas_end dw areas
areas times 2 * MAX_AREAS dw 0
number_bit:
%assign N 0
%rep 16
    dw 1 << N
%assign N N+1
%endrep
filename db 'DIGGER.SCO',0
need_ram db 'Digger requires 256 KiB RAM.',13,10,'$'
need_video db 'Digger requires Smart IO graphics.',13,10,'Update BIOS and Smart IO firmware.',13,10,'$'
%if ($-$$) > 0FE00h - 100h
    %error Not enough room for the DOS entry stack
%endif
