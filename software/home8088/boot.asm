BITS 16
CPU 8086
ORG 7C00h

; Single-sector FAT12 boot for the board's 1.44 MB disks. The BIOS enters
; at 0000:7C00. Keep scratch above the boot sector and below HOME8088.
KERNEL_SEG  equ 1000h
FAT_BUFFER  equ 8000h             ; nine sectors
ROOT_BUFFER equ 9200h             ; one sector at a time
ROOT_LBA    equ 1 + 2 * 9
DATA_LBA    equ ROOT_LBA + 14
END_CLUSTER equ 2880 - DATA_LBA + 2

    jmp short start
    nop
    db 'HB8088  '
    dw 512
    db 1
    dw 1                          ; the boot sector is the only reserved sector
    db 2
    dw 224, 2880
    db 0F0h
    dw 9
sectors_per_track: dw 18
    dw 2
    dd 0, 0
    db 0, 0, 29h
    dd 080880001h
    db 'HOME8088 OS'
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
    mov bx, FAT_BUFFER
    mov ax, 0209h
    mov cx, 2
    xor dx, dx
    int 13h
    jc failed
    mov si, kernel_name
    mov ax, KERNEL_SEG
    mov bp, 8192
    call load_file
    xor dx, dx
    jmp KERNEL_SEG:0000h

; DS:SI = 11-byte FAT name, AX = destination segment, BP = byte limit.
; Validate the entire chain including its final marker before executing.
load_file:
    push ax
    push ds
    pop es
    mov di, ROOT_LBA
.root:
    mov ax, di
    mov bx, ROOT_BUFFER
    call read_sector
    inc di
    mov bx, ROOT_BUFFER
.entry:
    cmp byte [bx], 0
    je failed
    test byte [bx+11], 18h         ; directory, volume or long-name entry
    jnz .skip
    push di
    push si
    mov di, bx
    mov cx, 11
    repe cmpsb
    pop si
    pop di
    je .found
.skip:
    add bx, 32
    cmp bx, ROOT_BUFFER + 512
    jb .entry
    cmp di, DATA_LBA
    jb .root
    jmp failed
.found:
    cmp word [bx+30], 0
    jne failed
    mov ax, [bx+28]
    test ax, ax
    jz failed
    cmp ax, bp
    ja failed
    add ax, 511
    mov cl, 9
    shr ax, cl
    mov bp, ax
    mov si, [bx+26]
    pop es
    xor bx, bx
.cluster:
    cmp si, 2
    jb failed
    cmp si, END_CLUSTER
    jae failed
    mov ax, si
    add ax, DATA_LBA - 2
    call read_sector
    add bx, 512
    mov di, si
    shr di, 1
    add di, si
    mov ax, [FAT_BUFFER+di]
    test si, 1
    jz .even
    mov cl, 4
    shr ax, cl
.even:
    and ax, 0FFFh
    mov si, ax
    dec bp
    jnz .cluster
    cmp si, 0FF8h
    jb failed
    ret

; AX = LBA on drive A, ES:BX = buffer. Clobbers AX/CX/DX.
read_sector:
    div byte [sectors_per_track]  ; track 0..159, sector index 0..17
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

kernel_name: db 'KERNEL  SYS'
error: db 'Kernel read failed. Reset to retry.', 13, 10, 0
    times 510-($-$$) db 0
    dw 0AA55h
