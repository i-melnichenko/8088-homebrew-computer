; Board adapter for the supplied DOS Prince of Persia 1.4 only.
; The image builder checks SHA-256. Keep MZ header, relocation sites,
; segment sizes, game logic and resource offsets in place.
BITS 16
CPU 8086
ORG 0

header equ 1330h
lib equ $$ + header + 0C740h    ; driver segment in the load module
%macro original_to 1
    incbin "PRINCE.EXE", ($-$$), (header + %1 - ($-$$))
%endmacro

screen equ 5BD0h                ; segment in the VGA driver descriptor
keys equ 29A1h                  ; make/break table, indexed by XT scan code
dac equ 64000
page_size equ dac + 768

original_to 0Ch                 ; first far call from main, keep segment fixup
    dw allocate - lib

original_to 1611h               ; Shift action independent of BDA modifiers
    mov al, [keys+2Ah]
    sub [4C8Ah], al
    retf

original_to 0C74Dh
    jmp near poll
original_to 0C767h              ; retain DOS break/error handlers only
    push es
    push ds
    push cs
    pop ds
    jmp near lib+87h
original_to 0C7E2h              ; DOS restores 23h and 24h on termination
    retf
original_to 0C95Ah              ; no PC game port
    jmp near lib+292h
original_to 0E542h
    jmp near read_dac
original_to 0EFCCh
    mov al, 3
    nop
original_to 0F4D5h              ; select the included 256-color driver
    jmp near lib+2DBAh

; Storage in the unused planar video driver, between MZ relocation
; sites 106E7h and 10EC6h. All routines below run under the driver CS.
original_to 10800h
mirror: dw 0
old_tick: dd 0
game_ds: dw 0
fraction: dw 0

allocate:
    ; Reserve before the C heap expands. DOS releases this block at exit.
    mov ah, 48h
    mov bx, (2 * page_size) / 16
    int 21h
    jc .failed
    mov [cs:screen], ax
    mov es, ax
    add ax, page_size / 16
    mov [cs:mirror-lib], ax
    cld
    xor di, di
    xor ax, ax
    mov cx, page_size / 2
    rep stosw
    mov es, [cs:mirror-lib]
    xor di, di
    mov cx, page_size / 2
    rep stosw
    jmp near lib+0CEDh
.failed:
    mov dx, ram_error-lib
    jmp short fail
ram_error: db 'Prince needs more RAM.',13,10,'$'
video_error: db 'Prince needs Smart IO mode 13h.',13,10,'$'
fail:
    push ds
    push cs
    pop ds
    mov ah, 9
    int 21h
    pop ds
    jmp near lib+0CBEh          ; exit(1) through the game CRT

; Leave IRQ0, IRQ1 and PIT hardware with the ROM. Generate 60 Hz
; counters from 18.2065 Hz BIOS ticks using a fractional accumulator.
start_timer:
    mov word [32E8h], 60
    mov [cs:game_ds-lib], ds
    push es
    mov ax, 351Ch
    int 21h
    mov [cs:old_tick-lib], bx
    mov [cs:old_tick-lib+2], es
    pop es
    push ds
    push cs
    pop ds
    mov dx, tick-lib
    mov ax, 251Ch
    int 21h
    pop ds
    retf 2
stop_timer:
    push ds
    lds dx, [cs:old_tick-lib]
    mov ax, 251Ch
    int 21h
    pop ds
    retf
tick:
    push ds
    push ax
    push bx
    mov ds, [cs:game_ds-lib]
    mov ax, 3
    add word [cs:fraction-lib], 19367
    adc ax, 0
    add [32F2h], ax
    adc word [32F4h], 0
    mov bx, 8
.next:
    sub [bx+32E8h], ax
    jnc .ok
    mov word [bx+32E8h], 0
.ok:
    sub bx, 2
    jnz .next
    pop bx
    pop ax
    pop ds
    jmp far [cs:old_tick-lib]

; Maintain the game's original keyboard state as well as its event
; stream. A short press between samples counts for one poll.
poll:
    push cx
    mov ah, 80h
    int 16h
    jc .quit
    mov bl, al
    mov cx, 12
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

; Trap only completed rows of blits targeting the real display.
; Offscreen compositing retains the original CPU-only paths.
copy_row:
    push si
    mov si, [bp-2]
    mov cx, [bp-16h]
    pushf
    pop ax
    test ax, 400h               ; right-to-left overlapping copy
    jz .forward
    sub si, cx
    inc si
.forward:
    call present
    pop si
    dec word [bp-18h]
    ret
mask_row:
    push si
    mov cx, [bp-10h]
    mov si, di
    sub si, cx
    call present
    pop si
    dec word [bp-12h]
    ret
sprite_row:
    push si
    mov cx, [bp-0Eh]
    mov si, [bp-6]
    call present
    pop si
    dec word [bp-10h]
    ret
fill_row:
    push si
    mov si, dx
    mov cx, [bp-4]
    call present
    pop si
    dec si
    jz .end
    add dx, [bp-2]
    or si, si
.end:
    ret

; ES:SI and CX describe one row or DAC range. Compare with the last
; confirmed bytes, dropping identical prefix and suffix of each span.
present:
    pushf
    push ax
    mov ax, es
    cmp ax, [cs:screen]
    jne .skip
    push bx
    push dx
    push di
    push ds
    push es
    cld
    mov ds, ax
    mov es, [cs:mirror-lib]
    mov bx, si
    add bx, cx
    jc .done
    cmp bx, page_size
    ja .done
.next:
    mov cx, bx
    sub cx, si
    jz .done
    mov di, si
    repe cmpsb
    je .done
    dec si
    mov dx, si
    mov cx, bx
    sub cx, si
    cmp cx, 256
    jbe .tail
    mov cx, 256
.tail:
    add si, cx
    push si
    dec si
    mov di, si
    std
    repe cmpsb
    cld
    add si, 2
    mov cx, si
    sub cx, dx
    mov si, dx
    mov di, dx
    mov ah, 80h
    int 10h
    jc .failed
    rep movsb
.failed:
    pop si
    jmp short .next
.done:
    pop es
    pop ds
    pop di
    pop dx
    pop bx
.skip:
    pop ax
    popf
    ret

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
    call present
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
    call present
.end:
    pop di
    pop si
    pop es
    pop ds
    pop bp
    retf 10
%if ($-$$) > header+10EC6h
    %error adapter overlaps an MZ relocation
%endif

original_to 122F4h
    mov ax, 13h
    int 10h
    jnc .ready
    mov dx, video_error-lib
    jmp near fail
.ready:
    jmp short lib+5BC8h
original_to 124ACh
    call copy_row
original_to 12797h
    call mask_row
original_to 1287Dh
    call fill_row
    jz lib+60D8h
    nop
original_to 1298Eh
    call sprite_row
original_to 12F9Ch              ; PC speaker would take over PIT/IRQ0
    xor ax, ax
    ret 8
original_to 135BEh
    jmp near start_timer
original_to 1366Fh
    jmp near stop_timer
original_to 13D97h
    jmp near write_dac
original_to 13DEDh
    jmp near write_color
original_to 13E1Eh              ; no VGA retrace status port
    retf
incbin "PRINCE.EXE", ($-$$)
