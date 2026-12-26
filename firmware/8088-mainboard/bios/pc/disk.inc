; Floppy INT 13h subset: reset, status, CHS read/write/verify, format, parameters,
; type and change line.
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
    cmp ah, 5                   ; read, write, verify, format
    jbe .transfer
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
    call pc_geometry
    mov cx, [di]                 ; last cylinder, sectors per track
    mov [ss:bp - 6], cx
    inc al
    mov ah, 1
    mov [ss:bp - 8], ax
    mov cl, [di+PC_TYPE]
    mov [ss:bp - 4], cl
    add di, PC_DPT
    mov [ss:bp - 12], di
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
    test ah, 1                  ; write and format
    jnz .protected
.ready:
    mov al, [ss:bp - 2]
    jmp short .read
.drive_a:
    test ah, 1
    jz .read
    RUNTIME_ENTER
    cmp byte [es:PC_WRITABLE], 1
    RUNTIME_LEAVE
    jne .protected
.read:
    call pc_is_booted
    jnc .not_ready
    call pc_geometry
    cmp byte [ss:bp - 1], 5
    jne .span
    call pc_track_layout
    jc .invalid
    mov al, [di]                ; the whole track
    mov cl, 1
.span:
    xor ah, ah
    test al, al
    jz .invalid
    cmp al, 18
    ja .invalid
    mov si, ax                ; sectors remaining
    cmp ch, [di+1]
    ja .invalid
    cmp dh, 1
    ja .invalid
    cmp cl, 1
    jb .invalid
    cmp cl, [di]              ; also rejects cylinder bits 8 and 9
    ja .invalid
    mov al, ch
    shl al, 1
    add al, dh
    mul byte [di]             ; (cylinder * 2 + head) * sectors per track
    xor ch, ch
    dec cx
    add ax, cx
    mov dx, ax                ; first LBA
    add ax, si
    cmp ax, [di+PC_COUNT]     ; check the whole span before the first transfer
    ja .invalid
    mov di, dx
    cmp byte [ss:bp - 8], 0
    je .buffer
    or di, SD_B_TAG            ; remains disjoint across the validated span
.buffer:
    cmp byte [ss:bp - 1], 4
    jae .check_change           ; verify and format transfer no data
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
    test byte [ss:bp - 1], 1
    jnz .write_sector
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
    LOAD_BANK ax
    mov es, ax
    mov di, PC_SECTOR
    mov cx, 256
    cmp byte [ss:bp - 1], 5
    je .fill
    mov ds, [ss:bp - 16]
    mov si, bx
    rep movsw
    jmp short .filled
.fill:
    xor ax, ax
    mov ds, ax
    lds si, [1Eh * 4]           ; fill byte of the diskette parameters
    mov al, [si+8]
    mov ah, al
    rep stosw
.filled:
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

