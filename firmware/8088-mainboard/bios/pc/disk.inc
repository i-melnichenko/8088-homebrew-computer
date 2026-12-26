; Floppy INT 13h subset: reset, status, CHS read/write/verify, parameters, type
; and change line.
pc_disk:
    API_ENTER
    test dl, dl
    jz .dispatch
    cmp dl, 1
    jne .not_installed
    RUNTIME_ENTER
    cmp byte [es:PC_SD], 1
    RUNTIME_LEAVE
    jne .not_installed
.dispatch:
    cmp ah, 0
    je .reset
    cmp ah, 1
    je .status
    cmp ah, 2
    je .transfer
    cmp ah, 3
    je .transfer
    cmp ah, 4
    je .transfer
    cmp ah, 8
    je .parameters
    cmp ah, 15h
    je .type
    cmp ah, 16h
    je .change
    mov ah, 1
    jmp .error
.reset:
    RUNTIME_ENTER
    cmp byte [es:PC_MOUNTED], 1
    RUNTIME_LEAVE
    jne .not_ready
    xor ax, ax
    jmp .success
.status:
    RUNTIME_ENTER
    mov bl, dl
    xor bh, bh
    mov ah, [es:PC_LAST+bx]
    RUNTIME_LEAVE
    test ah, ah
    jnz .error
    jmp .success
.parameters:
    RUNTIME_ENTER
    mov al, [es:PC_SD]          ; one UART drive or two Smart IO slots
    cmp byte [es:PC_MOUNTED], 1
    RUNTIME_LEAVE
    jne .not_ready
    mov word [ss:bp - 6], 4F12h ; cylinder 79, 18 sectors
    inc al
    mov ah, 1
    mov [ss:bp - 8], ax
    mov byte [ss:bp - 4], 4     ; 1.44-MiB floppy
    mov word [ss:bp - 12], pc_disk_table
    mov [ss:bp - 16], cs
    xor ax, ax
    jmp .save_status
.type:
    RUNTIME_ENTER
    mov ah, [es:PC_SD]          ; the UART disk stays the same until Reset
    RUNTIME_LEAVE
    inc ah                      ; 1=floppy, 2=floppy with a change line
    jmp .success
.change:
    call pc_disk_changed
    jc .error
    xor ah, ah
    jmp .success
.protected:
    mov ah, 3
    jmp .error
.not_installed:
    cmp ah, 16h
    mov ah, 80h
    jne .return_error
    mov ah, 1                   ; an invalid drive number, not an open door
    jmp .return_error
.not_ready:
    mov ah, 80h
    jmp .error
.transfer:
    test dl, dl
    jz .drive_a
    RUNTIME_ENTER
    mov al, [es:SD_DRIVES + SD_RECORD]
    RUNTIME_LEAVE
    cmp al, SD_RW
    je .ready
    cmp al, SD_RO
    jne .not_ready
    cmp ah, 3
    je .protected
.ready:
    mov al, [ss:bp - 2]
    jmp short .read
.drive_a:
    cmp ah, 3
    jne .read
    RUNTIME_ENTER
    cmp byte [es:PC_WRITABLE], 1
    RUNTIME_LEAVE
    jne .protected
.read:
    call pc_is_booted
    jnc .not_ready
    xor ah, ah
    test al, al
    jz .invalid
    cmp al, 18
    ja .invalid
    mov si, ax                ; sectors remaining
    cmp ch, 80
    jae .invalid
    test cl, 0C0h
    jnz .invalid
    cmp dh, 1
    ja .invalid
    mov al, ch
    xor ah, ah
    shl ax, 1
    xor ch, ch
    mov dl, dh
    xor dh, dh
    add ax, dx
    mov dx, 18
    mul dx
    cmp cl, 1
    jb .invalid
    cmp cl, 18
    ja .invalid
    dec cx
    add ax, cx
    mov di, ax                ; first LBA
    add ax, si
    cmp ax, 2880
    ja .invalid
    cmp byte [ss:bp - 8], 0
    je .buffer
    or di, SD_B_TAG            ; remains disjoint across the validated span
.buffer:
    cmp byte [ss:bp - 1], 4
    je .check_change            ; verify has no buffer
    mov ax, si
    mov dx, 512
    mul dx
    add ax, bx
    jnc .dma_ok
    test ax, ax
    jnz .dma                       ; ending exactly on the boundary is valid
.dma_ok:
    ; Validate physical destination against conventional RAM and low IVT/BDA.
    push bx
    mov ax, [ss:bp - 16]
    mov dx, 16
    mul dx
    add ax, bx
    adc dx, 0
    test dx, dx
    jnz .above_low
    cmp ax, 0500h
    jb .bad_dest
.above_low:
    mov cx, si
    push cx
    mov cl, 9
    shl si, cl
    add ax, si
    adc dx, 0
    pop si
    push dx
    push ax
    push es
    xor ax, ax
    mov es, ax
    mov ax, [es:0413h]
    pop es
    mov bx, 1024
    mul bx
    mov cx, ax
    mov bx, dx
    pop ax
    pop dx
    cmp dx, bx
    ja .bad_dest
    jb .valid_dest
    cmp ax, cx
    ja .bad_dest
.valid_dest:
    pop bx
.check_change:
    ; As on the AT, the first transfer after a change fails once. DOS then
    ; checks the disk before it writes buffers that belong to the old one.
    mov dl, [ss:bp - 8]
    call pc_disk_changed
    jc .error
.next:
    mov ax, di
    cmp byte [ss:bp - 1], 3
    je .write_sector
    call pc_read_sector
    jc .transfer_error
    cmp byte [ss:bp - 1], 4
    je .sector_done
    push ds
    push es
    push si
    push di
    push cx
    LOAD_BANK ax
    mov ds, ax
    mov es, [ss:bp - 16]
    mov si, PC_SECTOR
    mov di, bx
    mov cx, 256
    rep movsw
    pop cx
    pop di
    pop si
    pop es
    pop ds
    jmp .sector_done
.write_sector:
    push ds
    push es
    push si
    push di
    push cx
    mov ds, [ss:bp - 16]
    LOAD_BANK ax
    mov es, ax
    mov si, bx
    mov di, PC_SECTOR
    mov cx, 256
    rep movsw
    pop cx
    pop di
    pop si
    pop es
    pop ds
    mov ax, di
    call pc_write_sector
    jc .transfer_error
.sector_done:
    add bx, 512
    inc di
    dec si
    jnz .next
    mov al, [ss:bp - 2]
    xor ah, ah
    jmp .success
.transfer_error:
    RUNTIME_ENTER
    mov ah, [es:PC_ERROR]
    RUNTIME_LEAVE
    jmp .error
.bad_dest:
    pop bx
.dma:
    mov ah, 9
    jmp .error
.invalid:
    mov ah, 4
.error:
    RUNTIME_ENTER
    mov bl, [ss:bp - 8]
    xor bh, bh
    mov [es:PC_LAST+bx], ah
    RUNTIME_LEAVE
.return_error:
    mov byte [ss:bp - 2], 0
    mov [ss:bp - 1], ah
    or word [ss:bp + 6], 1
    jmp api_return
.success:
    mov dl, [ss:bp - 8]
.save_status:
    RUNTIME_ENTER
    mov bl, dl
    xor bh, bh
    mov byte [es:PC_LAST+bx], 0
    RUNTIME_LEAVE
    mov [ss:bp - 2], ax
    jmp api_board_ok

; INT 1Eh and ES:DI of AH=08h: the parameters of a 1.44-MB drive. DOS copies them.
pc_disk_table:
    db 0DFh, 02h                ; step rate, head unload and load times
    db 25h                      ; motor off delay in ticks
    db 2, 18                    ; 512 bytes, sectors per track
    db 1Bh, 0FFh, 6Ch           ; gap, data length, gap for formatting
    db 0F6h                     ; fill byte
    db 0Fh, 8                   ; head settle time, motor start time

; DL=installed drive. CF=1: AH=80h without a disk, or AH=06h once after a
; change. The change stays pending while the drive is empty. Clobbers AH.
pc_disk_changed:
    push bx
    push es
    push ax
    LOAD_BANK ax
    mov es, ax
    pop ax
    mov ah, 80h
    cmp byte [es:PC_MOUNTED], 1
    jne .report
    xor bx, bx
    test dl, dl
    jz .slot
    mov bl, SD_RECORD
.slot:
    cmp byte [es:PC_SD], 0
    je .same                        ; UART cannot change its disk
    mov bl, [es:SD_DRIVES+bx]
    dec bl
    cmp bl, SD_RW                   ; ready: read only or read/write
    jae .report
    mov bl, dl
    xor bh, bh
    mov ah, 6
    cmp byte [es:PC_CHANGED+bx], 0
    mov byte [es:PC_CHANGED+bx], 0
    jne .report
.same:
    clc
    jmp short .done
.report:
    stc
.done:
    pop es
    pop bx
    ret

; AX=LBA. Host supplies chunks while normal keyboard/terminal frames continue.
pc_read_sector:
    push bx
    mov bl, 1
    jmp pc_transfer_sector

; AX=LBA, PC_SECTOR holds source bytes. Wait for Smart IO or host commit.
pc_write_sector:
    push bx
    mov bl, 2
pc_transfer_sector:
    push cx
    push dx
    push si
    push es
    push ax
    LOAD_BANK ax
    mov es, ax
    pop ax
    cmp byte [es:PC_MOUNTED], 1
    jne .error
    test ax, SD_B_TAG
    jnz .dispatch               ; B checked by pc_disk, never sent to UART
    cmp bl, 2
    jne .dispatch
    cmp byte [es:PC_WRITABLE], 1
    jne .protected
.dispatch:
    cmp byte [es:PC_SD], 0
    je .start
    call sd_sector
    jmp .complete
.start:
    test ax, SD_B_TAG
    jnz .error
    mov [es:PC_LBA], ax
    inc word [es:PC_REQUEST]
    mov word [es:PC_RECEIVED], 0
    mov byte [es:PC_ERROR], 0
    mov [es:PC_PENDING], bl
    mov si, [es:RT_TICKS]
    mov dx, 32
    xor bx, bx
.wait:
    call runtime_enable
    call runtime_pump
    cmp byte [es:PC_PENDING], 0
    je .complete
    cmp byte [es:BIOS_STATE_BASE + API_HOST_MODE], 2
    jne .error
    mov ax, [es:RT_TICKS]
    sub ax, si
    cmp ax, 183                  ; about ten seconds
    jae .error
    dec bx
    jnz .wait
    dec dx
    jnz .wait
    jmp .error
.protected:
    mov byte [es:PC_ERROR], 3
    jmp .complete
.error:
    mov byte [es:PC_PENDING], 0
    mov byte [es:PC_ERROR], 80h
.complete:
    cmp byte [es:PC_ERROR], 0
    jne .failed
    pop es
    pop si
    pop dx
    pop cx
    pop bx
    clc
    ret
.failed:
    pop es
    pop si
    pop dx
    pop cx
    pop bx
    stc
    ret

