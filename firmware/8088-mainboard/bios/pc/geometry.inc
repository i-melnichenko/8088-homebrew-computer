; Format indices are shared by DISK_MOUNT and the high nibble of each
; Smart IO drive mode. Zero keeps both original 1.44 MB protocols intact.
; DL=installed drive, DS=ROM. Returns DI=ROM format, preserves other registers.
pc_geometry:
    push ax
    RUNTIME_ENTER
    mov al, [es:PC_UART_MEDIA]
    cmp byte [es:PC_SD], 0
    je .index
    mov al, dl
    xor ah, ah
    mov di, ax
    mov al, [es:SD_MEDIA+di]
.index:
    RUNTIME_LEAVE
    xor ah, ah
    shl ax, 1
    mov di, ax
    mov di, [pc_formats+di]
    pop ax
    ret

; INT 13h/AH=05h. DI=ROM format, CH=cylinder, DH=head, caller's ES:BX=C, H, R, N
; of each sector, INT 1Eh=their number. CF=1 unless this is a track of the image,
; which cannot change its size. Clobbers AX, CL, SI.
pc_track_layout:
    push es
    xor ax, ax
    mov es, ax
    les si, [es:1Eh * 4]
    mov cl, [es:si+4]
    cmp cl, [di]
    jne .bad
    mov es, [ss:bp - 16]
    mov si, bx
.sector:
    es lodsw
    cmp al, ch
    jne .bad
    cmp ah, dh
    jne .bad
    es lodsw
    dec al                          ; the order sets the interleave, ignore it
    cmp al, [di]
    jae .bad
    cmp ah, 2                       ; 512 bytes
    jne .bad
    dec cl
    jnz .sector
    pop es                          ; CF=0 from the last CMP
    ret
.bad:
    pop es
    stc
    ret

pc_formats: dw pc_1440, pc_360, pc_720
PC_TYPE  equ 2
PC_COUNT equ 3
PC_DPT   equ 5

; Cylinders, sectors per track, INT 13h drive type, read gap, format gap.
; The last eleven bytes are the diskette parameter table for ES:DI / INT 1Eh.
%macro PC_FORMAT 5
    db %2, %1 - 1, %3
    dw %1 * 2 * %2
    db 0DFh, 02h, 25h, 2, %2, %4, 0FFh, %5, 0F6h, 0Fh, 8
%endmacro
pc_1440: PC_FORMAT 80, 18, 4, 1Bh, 6Ch
pc_360:  PC_FORMAT 40,  9, 1, 2Ah, 50h
pc_720:  PC_FORMAT 80,  9, 3, 2Ah, 50h

ui_capacities: dw .hd, .small, .dd
.hd:    db '1.44 MB',0
.small: db '360 KB',0
.dd:    db '720 KB',0
