; Board-specific build of the supplied 57,412-byte Windmill DOS binary.
; The image builder checks its SHA-256 before NASM runs. Offsets below
; include the PSP. Keep the original program's code/data addresses fixed.
BITS 16
CPU 8086
ORG 100h

%macro original_to 1
    incbin "DIGGER.COM", ($-$$), (%1 - 100h - ($-$$))
%endmacro

VRAM        equ 1900h           ; above the entire game stack segment
PREVIOUS    equ VRAM + 400h
END_SEG     equ PREVIOUS + 400h
SCORES      equ 0046h           ; original sector buffer in game DS
SCAN        equ 064Bh
HELD_DIR    equ 064Ch
HELD_FIRE   equ 0654h
DISPATCH    equ 0D95h           ; game's scan-code dispatcher
DRAW        equ 3D4Eh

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

; Replace each MOV AX,B800h in the fill, pixel, sprite and title routines.
%macro use_vram 1
    original_to %1
    call video_segment
%endmacro
use_vram 046Ch
use_vram 052Ah
use_vram 053Eh
use_vram 0B2Eh
use_vram 0B4Dh
use_vram 0C01h
use_vram 0C22h
original_to 0CDCh               ; joystick
    ret
original_to 0D27h               ; no XT keyboard controller or IRQ1
    ret
original_to 0D50h
    ret
use_vram 10C7h
original_to 55F3h               ; collision checks read the same page
    call video_segment
    mov [0667h], ax
original_to 5A6Bh               ; skip joystick detection
    mov word [040ACh], 0
original_to 5A7Eh
    jmp 05AD5h
original_to 5BA0h               ; title screen poll
    call frame_scan
original_to 6540h               ; CGA palette busy loop during initials
    jmp present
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
original_to 88BDh               ; end-of-life animation
    call animation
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
    add ax, VRAM
    mov [buffer], ax
    mov es, ax
    xor ax, ax
    xor di, di
    mov cx, 4000h               ; two consecutive 16 KiB pages
    rep stosw
    push cs
    pop es
    cli
    mov ax, 08E60h
    jmp 0104h
.small:
    mov dx, need_ram
    jmp error

video_segment:
    mov ax, [cs:buffer]
    ret

enter_graphics:
    mov ax, 4
    int 10h
    jc video_error
    mov ax, 0FFFFh
    ret

title:
    call enter_graphics
    mov ax, 0B00h
    mov bx, 0100h
    int 10h
    push es
    call video_segment
    add ax, 400h
    mov es, ax
    xor ax, ax
    xor di, di
    mov cx, 2000h
    rep stosw
    pop es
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

; Compare packed CGA words in conventional RAM. Group nearby changes
; to amortize INT 10h and address strobes, with a 256-byte cap per call.
present:
    push ax
    push bx
    push cx
    push dx
    push si
    push di
    push ds
    push es
    cld
    call video_segment
    mov ds, ax
    add ax, 400h
    mov es, ax
    xor si, si
.scan:
    mov cx, 4000h
    sub cx, si
    jz .done
    shr cx, 1
    mov di, si
    repe cmpsw
    je .done
    sub si, 2
    mov dx, si
    mov bx, si
.more:
    lodsw
    cmp ax, [es:si-2]
    je .gap
    mov [es:si-2], ax
    mov bx, si
.gap:
    mov ax, si
    sub ax, bx
    cmp ax, 6
    jae .send
    cmp si, 4000h
    jae .send
    mov ax, si
    sub ax, dx
    cmp ax, 256
    jb .more
.send:
    mov cx, bx
    sub cx, dx
    push si
    mov si, dx
    mov ah, 80h
    int 10h
    pop si
    jc video_error
    jmp .scan
.done:
    pop es
    pop ds
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    pop ax
    ret

player_label:
    call present
    jmp 023Fh
animation:
    call present
    jmp DRAW
frame:
    call frame_scan
    ; Keep short taps from the BIOS queue, plus live steering while the
    ; BLE key is held. Digger numbers directions counterclockwise in 45° steps.
    mov ah, 80h
    int 16h
    jc video_error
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
read_scan:
    ; A BIOS peek advances one step of the asynchronous C0h exchange.
    ; Complete a tagged poll before the next long frame comparison.
    mov cx, 12
.poll:
    mov ah, 1
    int 16h
    jnz .take
    loop .poll
    jmp short .empty
.take:
    xor ah, ah
    int 16h
    cmp ah, 44h                 ; F10 back to COMMAND.COM
    je quit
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
.empty:
    mov al, [SCAN]
    ret
pause_game:
    call present
    mov byte [SCAN], 0
.wait:
    call read_scan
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

buffer dw 0
filename db 'DIGGER.SCO',0
need_ram db 'Digger requires 256 KiB RAM.',13,10,'$'
need_video db 'Digger requires Smart IO graphics.',13,10,'Update BIOS and Smart IO firmware.',13,10,'$'
%if ($-$$) > 0FE00h
    %error Not enough room for the DOS entry stack
%endif
