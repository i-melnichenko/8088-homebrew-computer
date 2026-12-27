BITS 16
CPU 8086
ORG 7C00h

; IO.SYS needs the first root sector at 0000:0500 and its 711-byte
; loader at 0070:0000. It resumes reading at the next cluster boundary.
ROOT_BUFFER equ 0500h
IO_SEG      equ 0070h

    jmp short start
    nop
    db 'MSDOS3.3'
    dw 512
cluster: db 1
    dw 1                         ; reserved sector
    db 2                         ; FAT copies
entries: dw 224
    dw 2880
media: db 0F0h
fat_size: dw 9
per_track: dw 18
heads: dw 2
hidden: dd 0
    dd 0
drive: db 0
    db 0, 29h
    dd 080880331h
    db 'MSDOS 331  '
    db 'FAT12   '

start:
    cli
    xor ax, ax
    mov ss, ax
    mov sp, 7C00h
    mov ds, ax
    mov es, ax
    sti
    cld
    mov si, loading
    call print

    mov bx, ROOT_BUFFER
    mov ax, [fat_size]
    shl ax, 1
    inc ax
    add ax, [hidden]              ; 0 on A, one track on C
    call read_sector
    mov si, names
    mov di, ROOT_BUFFER
    mov cx, 11
    repe cmpsb
    jne failed
    cmp word [ROOT_BUFFER + 26], 2
    jne failed
    mov di, ROOT_BUFFER + 32
    mov cx, 11
    repe cmpsb
    jne failed

    mov bx, [entries]
    mov cl, 4
    shr bx, cl                    ; 16 directory entries per sector
    add ax, bx
    push ax                       ; absolute LBA of cluster 2
    mov bx, IO_SEG * 16
    xor cx, cx
    mov cl, [cluster]
    cmp cl, 2
    jae .load
    mov cl, 2                     ; two one-sector clusters on A
.load:
    call read_sector
    inc ax
    add bx, 512
    loop .load
    pop bx
    mov ch, [media]
    xor dx, dx
    mov dl, [drive]
    jmp IO_SEG:0000h

; AX = absolute LBA, ES:BX = buffer. All loader reads are below cylinder 256.
read_sector:
    push ax
    push cx
    xor dx, dx
    div word [per_track]
    mov cx, dx
    inc cx
    xor dx, dx
    div word [heads]
    mov dh, dl
    mov ch, al
    mov dl, [drive]
    mov ax, 0201h
    int 13h
    jc failed
    pop cx
    pop ax
    ret

failed:
    mov si, error
    call print
.wait:
    mov ah, 1
    int 16h
    jmp .wait

print:
    lodsb
    test al, al
    jz .done
    mov ah, 0Eh
    xor bx, bx
    int 10h
    jmp print
.done:
    ret

names:   db 'IO      SYS', 'MSDOS   SYS'
loading: db 'Loading MS-DOS 3.31...', 13, 10, 0
error:   db 'DOS boot failed. Reset to retry.', 13, 10, 0
    times 510-($-$$) db 0
    dw 0AA55h
