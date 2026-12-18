; Smart IO rev 1.0, C0h. SD reply in the existing PC_SECTOR buffer.
; DS=ROM, ES=runtime bank. Never use application SS for BIOS data.
SD_LIST       equ 1
SD_MOUNT      equ 2
SD_READ       equ 3
SD_MAX        equ 16
SD_NAME       equ 17
SD_CATALOG    equ 1 + SD_MAX * SD_NAME

; AL=outgoing strobe, AH=expected high nibble. Return AL=low nibble.
; Stable duplicate reads, one OUT per nibble, no implicit retries on U4.
; Preserve BX, CX, SI, DI, BP. CF on timeout. Disk commands may need
; several seconds for card init, data strobes have a much shorter limit.
sd_sample:
    out SMART_IO_PORT, al
    mov [es:SD_TAG], ah
    mov byte [es:SD_WAIT], 1
    mov dx, 1536
    cmp ah, 50h
    jne .again
    mov byte [es:SD_WAIT], 16        ; secondary bound if IRQ0 stops
    mov dx, 0FFFFh
.again:
    in al, SMART_IO_PORT
    mov [es:SD_SAMPLE_BYTE], al
    and al, 0F0h
    cmp al, ah
    jne .stale
    in al, SMART_IO_PORT
    cmp al, [es:SD_SAMPLE_BYTE]
    jne .stale
    and al, 0Fh
    ret
.stale:
    test dl, 7
    jnz .retry
    call runtime_pump
    mov ax, [es:RT_TICKS]
    sub ax, [es:SD_START]
    cmp ax, 18*5
    jae .timeout
    mov ah, [es:SD_TAG]
.retry:
    dec dx
    jnz .again
    dec byte [es:SD_WAIT]
    jnz .again
.timeout:
    stc
    ret

; AL=op, BX=12-bit argument. CF=error, AL=status (0=transport).
; Validated payload is 273 bytes of directory or a 512-byte sector.
sd_request:
    mov [es:SD_OPERATION], al
    call runtime_enable
    mov ax, [es:RT_TICKS]
    mov [es:SD_START], ax
    mov ax, 7FF6h
    call smart_exchange
    jc .error
    mov al, [es:SD_OPERATION]
    or al, 10h
    mov ah, 0A1h
    call smart_exchange
    jc .error
    mov al, bh
    or al, 20h
    mov ah, 0A2h
    call smart_exchange
    jc .error
    mov al, bl
    mov cl, 4
    shr al, cl
    or al, 30h
    mov ah, 0A3h
    call smart_exchange
    jc .error
    mov al, bl
    and al, 0Fh
    or al, 40h
    mov ah, 50h
    call sd_sample
    jc .error
    or al, al
    jnz .status
    mov cx, 512
    cmp byte [es:SD_OPERATION], SD_LIST
    jne .size
    mov cx, SD_CATALOG
.size:
    mov di, PC_SECTOR
    mov si, cx
.next:
    call .byte
    jc .error
    stosb
    test cl, 15
    jnz .continue
    call runtime_pump
.continue:
    loop .next
    call .byte
    jc .error
    mov bl, al
    call .byte
    jc .error
    mov bh, al
    mov cx, si
    mov si, PC_SECTOR
    call monitor_crc16
    cmp ax, bx
    jne .error
    clc
    ret
.error:
    xor al, al
.status:
    stc
    ret
.byte:
    mov ax, 0B050h
    call sd_sample
    jc .done
    push cx
    mov cl, 4
    shl al, cl
    pop cx
    push ax
    mov ax, 0C051h
    call sd_sample
    pop dx
    jc .done
    or al, dl
.done:
    ret

; AX=LBA. Caller has already checked the mount and request direction.
; Save a pending keyboard reply before replacing it with a disk request.
sd_sector:
    push di
    push bx
    mov bx, ax
    cmp byte [es:PC_SD_BOOT], 0
    je .read
    mov byte [es:PC_SD_BOOT], 0
    test bx, bx
    jz .ok                          ; mount already checked sector zero
.read:
    cmp bx, 2880
    jae .bad
    cmp byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_PAUSED
    je .bad
    cmp byte [es:BIOS_STATE_BASE + SMART_VIDEO], 0
    je .request
    push bx
    push es
    LOAD_STATE ax
    mov es, ax
    mov di, 128
.drain:
    cmp byte [es:SMART_PHASE], SMART_READY
    je .drained
    call smart_keyboard_drain
    call runtime_pump
    dec di
    jnz .drain
.drained:
    pop es
    pop bx
.request:
    mov al, SD_READ
    call sd_request
    jc .failed
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_READY
    cmp byte [es:BIOS_STATE_BASE + SMART_VIDEO], 0
    jne .ok
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_IDLE
.ok:
    mov byte [es:PC_ERROR], 0
    clc
    jmp short .done
.failed:
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_IDLE
    mov byte [es:BIOS_STATE_BASE + SMART_SETTLE], 0
.bad:
    mov byte [es:PC_ERROR], 80h
    stc
.done:
    pop bx
    pop di
    ret
