BITS 16
CPU 8086
ORG 7C00h

; MS-DOS 3.31 expects the first root sector at 0000:0500 and the first two
; clusters of IO.SYS at 0070:0000. Its first 711 bytes contain a loader
; that reads the rest of IO.SYS via the FAT, starting with cluster 4.
ROOT_BUFFER equ 0500h
IO_SEG      equ 0070h
ROOT_LBA    equ 1 + 2 * 9
DATA_LBA    equ ROOT_LBA + 14

    jmp short start
    nop
    db 'MSDOS3.3'
    dw 512
    db 1
    dw 1
    db 2
    dw 224, 2880
media: db 0F0h
    dw 9, 18, 2
    dd 0, 0
    db 0, 0, 29h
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
    mov ax, ROOT_LBA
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

    mov bx, IO_SEG * 16
    mov ax, DATA_LBA
    call read_sector
    mov bx, IO_SEG * 16 + 512
    mov ax, DATA_LBA + 1
    call read_sector
    mov bx, DATA_LBA
    mov ch, [media]
    xor dx, dx                    ; boot drive A
    jmp IO_SEG:0000h

; AX = LBA on A, ES:BX = buffer. Clobbers AX/CX/DX.
read_sector:
    mov cl, 18
    div cl
    mov cl, ah
    inc cl
    mov dh, al
    and dh, 1
    shr al, 1
    mov ch, al
    xor dl, dl
    mov ax, 0201h
    int 13h
    jc failed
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
