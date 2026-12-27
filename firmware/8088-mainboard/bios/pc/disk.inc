; INT 13h subset: reset, status, CHS read/write/verify, format, parameters, type
; and change line for floppies. Hard disk C is DL=80h, see hd_request.
pc_disk:
    API_ENTER
    test dl, dl
    jz .dispatch
    js .hard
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
.hard:
    cmp dl, 80h
    jne .not_installed
    RUNTIME_ENTER
    call hd_request
    RUNTIME_LEAVE
    jc .error
    jz .save_status
    jmp .buffer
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
    mov [bp - 6], cx
    inc al
    mov ah, 1
    mov [bp - 8], ax
    mov cl, [di+PC_TYPE]
    mov [bp - 4], cl
    add di, PC_DPT
    mov [bp - 12], di
    mov [bp - 16], cs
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
    mov al, [bp - 2]
    jmp short .read
.drive_a:
    test ah, 1
    jz .read
    RUNTIME_ENTER
    mov al, [es:PC_WRITABLE]
    RUNTIME_LEAVE
    cmp al, 1
    ja .not_ready               ; started from C with an empty A
    jb .protected
    mov al, [bp - 2]
.read:
    call pc_is_booted
    jnc .not_ready
    call pc_geometry
    cmp byte [bp - 1], 5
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
    cmp byte [bp - 8], 0
    je .floppy
    or di, SD_B_TAG            ; remains disjoint across the validated span
.floppy:
    xor dx, dx
; DX:DI=first sector as in sd_sector, SI=count, the span is valid.
.buffer:
    cmp byte [bp - 1], 4
    jae .check_change           ; verify and format transfer no data
    push dx
    mov ax, si
    mov dx, 512
    mul dx                      ; up to 64 KiB
    add ax, bx
    adc dx, 0
    sub ax, 1                   ; offset of the last byte
    sbb dx, 0
    jnz .bad_dest
    ; Validate physical destination against conventional RAM and low IVT/BDA.
    mov cl, 4
    shr ax, cl
    add ax, [bp - 16]           ; paragraph of the last byte
    jc .bad_dest
    mov cl, 6
    shr ax, cl                  ; its KiB
    push ds
    xor dx, dx
    mov ds, dx
    cmp ax, [0413h]
    pop ds
    jae .bad_dest
    mov ax, bx
    mov cl, 4
    shr ax, cl
    add ax, [bp - 16]           ; paragraph of the first byte
    cmp ax, 50h
    jb .bad_dest
    pop dx
.check_change:
    ; As on the AT, the first transfer after a change fails once. DOS then
    ; checks the disk before it writes buffers that belong to the old one.
    test dh, dh
    jnz .next                   ; C is fixed
    mov dl, [bp - 8]
    call pc_disk_changed
    mov dl, 0                   ; DX=0 again, keeps CF
    jc .error
.next:
    mov ax, di
    test byte [bp - 1], 1
    jnz .write_sector
    cmp byte [bp - 1], 4
    jne .read_sector
    test dh, dh
    jz .read_sector
    call pc_check_sector
    jnc .sector_done
    jmp .transfer_error
.read_sector:
    call pc_read_sector
    jc .transfer_error
    cmp byte [bp - 1], 4
    je .sector_done
    push ds
    push es
    push si
    push di
    push cx
    LOAD_BANK ax
    mov ds, ax
    mov es, [bp - 16]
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
    cmp byte [bp - 1], 5
    je .fill
    mov ds, [bp - 16]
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
    jnz .same_high
    inc dx                      ; only on C
.same_high:
    dec si
    jnz .next
    mov al, [bp - 2]
    xor ah, ah
    jmp .success
.transfer_error:
    RUNTIME_ENTER
    mov ah, [es:PC_ERROR]
    RUNTIME_LEAVE
    jmp .error
.bad_dest:
    pop dx
    mov ah, 9
    jmp .error
.invalid:
    mov ah, 4
.error:
    mov dl, [bp - 8]
    call pc_disk_status
.return_error:
    mov byte [bp - 2], 0
    mov [bp - 1], ah
    or word [bp + 6], 1
    jmp api_return
.success:
    mov dl, [bp - 8]
.save_status:
    mov [bp - 2], ax
    mov ah, 0
    call pc_disk_status
    jmp api_board_ok

; AH=last status of drive DL. C keeps it in the BDA. Clobbers BX.
pc_disk_status:
    RUNTIME_ENTER
    mov bl, dl
    xor bh, bh
    test dl, dl
    jns .save
    xor bx, bx
    mov es, bx
    mov bx, 0474h - PC_LAST
.save:
    mov [es:PC_LAST+bx], ah
    RUNTIME_LEAVE
    ret

hd_idle: db 0, 9, 0Ch, 0Dh, 10h, 11h, 14h ; reset, initialize, seek, ready, recalibrate, test
.end:

; INT 13h for DL=80h, ES=bank, other registers of the caller. CF=1: AH=error.
; ZF=1: done, AX=result, DL=80h. ZF=0: transfer as for pc_disk.buffer. Preserves BX.
hd_request:
    call hd_present
    mov al, ah
    mov ah, 80h
    jz .fail
    mov si, hd_idle
.idle:
    cmp al, [si]
    je .done
    inc si
    cmp si, hd_idle.end
    jb .idle
    cmp al, 1
    je .status
    cmp al, 8
    je .parameters
    cmp al, 15h
    je .type
    cmp al, 4
    ja .unsupported
    cmp al, 3
    jne .address
    mov ah, 3
    cmp byte [es:HD_MODE], SD_RO
    je .fail
.address:
    mov ah, 80h
    cmp byte [es:PC_MODE], 1        ; only after OS boot
    jne .fail
    mov al, [bp - 2]
    dec al
    js .invalid                     ; 1..128 sectors
    cbw
    inc ax
    mov si, ax
    mov al, ch
    mov ah, cl
    rol ah, 1
    rol ah, 1
    and ah, 3                       ; AX=cylinder
    cmp ax, [es:HD_TABLE]
    jae .invalid
    and cx, 3Fh                     ; CX=sector
    jz .invalid
    cmp cl, [es:HD_SECTORS]
    ja .invalid
    cmp dh, [es:HD_HEADS]
    jae .invalid
    push dx
    mov di, ax
    mov al, [es:HD_HEADS]
    mul byte [es:HD_SECTORS]
    mul di                          ; DX:AX=first sector of the cylinder
    mov di, ax
    pop ax
    mov al, ah
    mul byte [es:HD_SECTORS]
    add ax, cx
    dec ax
    add di, ax
    adc dx, 0
    mov ax, [es:HD_TOTAL]           ; check the whole span before the first transfer
    mov cx, [es:HD_TOTAL + 2]
    sub ax, di
    sbb cx, dx
    jnz .valid
    cmp ax, si
    jb .invalid
.valid:
    or dh, SD_C_TAG >> 8            ; ZF=CF=0
    ret
.done:
    mov ax, [bp - 2]
    xor ah, ah
    ret
.status:
    push ds
    xor ax, ax
    mov ds, ax
    mov ah, [0474h]
    pop ds
    test ah, ah
    jnz .fail
    ret
.parameters:
    mov ax, [es:HD_TABLE]
    dec ax
    dec ax                          ; the last cylinder is reserved, as on the PC/XT
    xchg al, ah
    ror al, 1
    ror al, 1
    or al, [es:HD_SECTORS]
    mov [bp - 6], ax
    mov ah, [es:HD_HEADS]
    dec ah
    mov al, 1
    mov [bp - 8], ax                ; last head, one hard disk
    xor ax, ax
    ret
.type:
    mov ax, [es:HD_TOTAL]
    mov [bp - 8], ax
    mov ax, [es:HD_TOTAL + 2]
    mov [bp - 6], ax
    mov ax, 0300h                   ; hard disk, CX:DX=sectors
    cmp al, al
    ret
.unsupported:
    mov ah, 1
    jmp short .fail
.invalid:
    mov ah, 4
.fail:
    stc
    ret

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

; DX:AX=sector of C. The module reads it without sending the data.
pc_check_sector:
    push bx
    mov bl, 3
    jmp short pc_transfer_sector

; DX:AX=sector as in sd_sector. For UART the host supplies chunks while normal
; keyboard/terminal frames continue.
pc_read_sector:
    push bx
    mov bl, 1
    jmp pc_transfer_sector

; DX:AX=sector, PC_SECTOR holds source bytes. Wait for Smart IO or host commit.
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
    test dh, dh
    jnz .dispatch               ; B and C checked by pc_disk, never sent to UART
    test ax, SD_B_TAG
    jnz .dispatch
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

