; Smart IO rev 1.0, C0h. SD reply in the existing PC_SECTOR buffer.
; DS=ROM, ES=runtime bank. Never use application SS for BIOS data.
SD_LIST       equ 1
SD_MOUNT      equ 2
SD_READ       equ 3
SD_WRITE      equ 4
SD_MOUNT_RW   equ 10
SD_PACKED     equ 11
SD_INVALID    equ 6
SD_PROTECTED  equ 7
SD_WRITE_ERR  equ 8
SD_MAX        equ 16
SD_NAME       equ 17
SD_CATALOG    equ 1 + SD_MAX * SD_NAME

; U4 holds the command, U8 holds the response. Acknowledge only two
; identical samples with the expected tag. Keep the hot path in registers.
; No new OUT on a stale read. CF=1 on timeout. Clobbers AX, DX.
%macro SD_RECEIVE 2
    mov al, %1
    out SMART_IO_PORT, al
    mov dx, 1535                   ; pump only after 32 consecutive stale samples
%%again:
    in al, SMART_IO_PORT
    mov ah, al
    and al, 0F0h
    cmp al, %2
    jne %%stale
    in al, SMART_IO_PORT
    cmp al, ah
    je %%ready
%%stale:
    test dl, 31
    jnz %%retry
    call runtime_pump
    mov ax, [es:RT_TICKS]
    sub ax, [es:SD_START]
    cmp ax, 18*5
    jae %%timeout
%%retry:
    dec dx
    jnz %%again
%%timeout:
    stc
    ret
%%ready:
%endmacro

; AL=data, BH preserved for receiving the CRC. CF=1 on timeout.
sd_byte:
    SD_RECEIVE 50h, 0B0h
    mov bl, al
    SD_RECEIVE 51h, 0C0h
    and al, 0Fh
    shl bl, 1
    shl bl, 1
    shl bl, 1
    shl bl, 1
    or al, bl
    ret

; Status can take seconds during card initialization. Keep a second
; bound for a stopped timer. AL=command, AH=reply tag. Returns AL=status.
sd_status_wait:
    mov ch, ah
    out SMART_IO_PORT, al
    mov byte [es:SD_WAIT], 16
    xor dx, dx
.again:
    in al, SMART_IO_PORT
    mov ah, al
    and al, 0F0h
    cmp al, ch
    jne .stale
    in al, SMART_IO_PORT
    cmp al, ah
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
.retry:
    dec dx
    jnz .again
    dec byte [es:SD_WAIT]
    jnz .again
.timeout:
    stc
    ret

; Same CCITT-FALSE polynomial and initial state as monitor_crc16.
; One ROM lookup per byte, no bit-at-a-time pass over each sector.
sd_crc_table:
%assign sd_i 0
%rep 256
    %assign sd_c (sd_i << 8)
    %rep 8
        %if sd_c & 08000h
            %assign sd_c ((sd_c << 1) ^ 01021h) & 0FFFFh
        %else
            %assign sd_c (sd_c << 1) & 0FFFFh
        %endif
    %endrep
    dw sd_c
    %assign sd_i sd_i + 1
%endrep

; Fold AL into SI. Preserve BX for packed MSBs or the write LBA.
%macro SD_CRC 0
    mov dx, si
    xor al, dh
    xor ah, ah
    shl ax, 1
    mov dh, dl
    xor dl, dl
    mov si, ax
    xor dx, [cs:sd_crc_table + si]
    mov si, dx
%endmacro

%macro SD_STORE 0
    stosb
    SD_CRC
%endmacro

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
    call sd_status_wait
    jc .error
    or al, al
    jnz .status
    cmp byte [es:SD_OPERATION], SD_WRITE
    je .write
    cmp byte [es:SD_OPERATION], SD_PACKED
    je sd_packed
    mov cx, 512
    cmp byte [es:SD_OPERATION], SD_LIST
    jne .size
    mov cx, SD_CATALOG
.size:
    mov di, PC_SECTOR
    mov si, 0FFFFh
.next:
    call sd_byte
    jc .error
    SD_STORE
    test cl, 15
    jnz .continue
    cmp byte [es:BIOS_STATE_BASE + API_HOST_MODE], 0
    je .continue
    call runtime_pump
.continue:
    loop .next
    call sd_byte
    jc .error
    mov bh, al
    call sd_byte
    jc .error
    mov ah, al
    mov al, bh
    cmp ax, si
    jne .error
    clc
    ret
.write:
    ; Bind the sector to its little-endian LBA. Wait for an exact echo
    ; of each nibble, then explicitly commit the complete checked frame.
    mov si, 0FFFFh
    mov al, bl
    SD_CRC
    mov al, bh
    SD_CRC
    mov di, PC_SECTOR
.send:
    mov al, [es:di]
    mov bl, al
    SD_CRC
    call sd_send_byte
    jc .error
    inc di
    test di, 15
    jnz .more
    call runtime_pump
.more:
    cmp di, PC_SECTOR + 512
    jb .send
    mov bx, si
    call sd_send_byte
    jc .error
    mov bl, bh
    call sd_send_byte
    jc .error
    mov ax, 0D051h                 ; Dxh leaves bit 7 set for keyboard poll 60h
    call sd_status_wait
    jc .error
    or al, al
    jnz .status
    ret
.error:
    xor al, al
.status:
    stc
    ret

; BL=data, CF=timeout. Clobbers AX, CX, DX. Same fast double sample as TFT.
sd_send_byte:
    mov al, bl
    mov cl, 4
    shr al, cl
    mov ah, al
    or al, 20h
    or ah, 0B0h
    call smart_video_exchange
    jc .done
    mov al, bl
    and al, 0Fh
    mov ah, al
    or al, 30h
    or ah, 0C0h
    jmp smart_video_exchange
.done:
    ret

; Packed reads: after status 50h each 50h/51h request toggles bit 0
; of U8. Sample twice, requesting the next part before updating CRC.
; A group has one header containing seven MSBs, then seven low parts.
; 512 data bytes + CRC = 73 full groups and a three-byte tail.
%macro SD_SAMPLE 2
%1:
    mov dx, 1535
%%again:
    in al, SMART_IO_PORT
    test al, 1
    %2 %%stale
    mov ah, al
    in al, SMART_IO_PORT
    cmp al, ah
    je %%ready                      ; equal samples clear CF
%%stale:
    test dl, 31
    jnz %%retry
    call runtime_pump
    mov ax, [es:RT_TICKS]
    sub ax, [es:SD_START]
    cmp ax, 18*5
    jae %%timeout
%%retry:
    dec dx
    jnz %%again
%%timeout:
    stc
%%ready:
    ret
%endmacro
SD_SAMPLE sd_odd, jz
SD_SAMPLE sd_even, jnz

; AH retains the current reply through the next OUT.
%macro SD_PART 2
    call %1
    jc .error
    mov al, %2
    out SMART_IO_PORT, al
%endmacro
%macro SD_HEADER 0
    mov al, 50h
    out SMART_IO_PORT, al
    SD_PART sd_odd, 51h
    mov bl, ah
    shr bl, 1
%endmacro
%macro SD_UNPACK 0
    mov al, ah
    shr bl, 1
    rcr al, 1
%endmacro

sd_packed:
    mov si, 0FFFFh
    mov di, PC_SECTOR
    mov cx, 73
.group:
    SD_HEADER
%assign sd_n 0
%rep 7
%if sd_n = 6
    call sd_even
    jc .error
%elif sd_n & 1
    SD_PART sd_odd, 51h
%else
    SD_PART sd_even, 50h
%endif
    SD_UNPACK
    SD_STORE
%assign sd_n sd_n+1
%endrep
    test cl, 3
    jnz .continue
    cmp byte [es:BIOS_STATE_BASE + API_HOST_MODE], 0
    je .continue
    call runtime_pump
.continue:
    dec cx
    jnz .group
    SD_HEADER
    SD_PART sd_even, 50h
    SD_UNPACK
    SD_STORE
    SD_PART sd_odd, 51h
    SD_UNPACK
    mov bh, al
    call sd_even
    jc .error
    SD_UNPACK
    mov ah, al
    mov al, bh
    cmp ax, si
    jne .error
    ; The final packed reply is even. Its bit 7 (CRC bit 14) may
    ; match the first keyboard tag. Park U8 on D5h via the reserved
    ; video control 49h in that case. No screen state is modified.
    test ah, 40h
    jnz .ok
    cmp byte [es:BIOS_STATE_BASE + SMART_VIDEO], 0
    je .ok
    mov ax, 7FE4h
    call smart_exchange
    jc .error
    mov ax, 0D599h
    call smart_exchange
    jc .error
.ok:
    clc
    ret
.error:
    xor al, al
    stc
    ret

; Only after relocation, reuse the monitor scratch area for verified
; sectors. Linear tag search avoids collisions between FAT and file data.
SD_SLOTS equ 56
SD_DATA equ FLASHER_BASE
%if SD_DATA + SD_SLOTS * 512 > SRAM_STACK_BOTTOM || SD_TAGS + 2 * SD_SLOTS > RT_RING
    %error SD cache exceeds reserved BIOS memory
%endif

; ES=runtime bank. Clobbers AX, CX, DI.
sd_invalidate:
    mov byte [es:SD_READ_MODE], SD_PACKED
    mov di, SD_TAGS
    mov cx, SD_SLOTS
    mov ax, 0FFFFh
    rep stosw
    mov word [es:SD_VICTIM], 0
    ret

; ES:SI -> ES:DI. Caller saves SI, DI and CX.
sd_copy:
    push ds
    push es
    pop ds
    mov cx, 256
    rep movsw
    pop ds
    ret

; AX=LBA, BL=1 read or 2 write. Caller has checked write permission.
; Save a pending keyboard reply before replacing it with a disk request.
sd_sector:
    push di
    push bx
    cmp ax, 2880
    jae .bad
    cmp byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_PAUSED
    je .bad
    cmp bl, 2
    mov bx, ax
    je .write
    cmp byte [es:PC_SD_BOOT], 0
    je .read
    mov byte [es:PC_SD_BOOT], 0
    test bx, bx
    jz .ok                          ; mount already checked sector zero
.read:
    mov al, [es:SD_READ_MODE]
    mov [es:SD_OPERATION], al
    mov ax, bx
    mov di, SD_TAGS
    mov cx, SD_SLOTS
    repne scasw
    jne .miss
    sub di, SD_TAGS + 2
    mov ax, di
    xchg al, ah
    add ax, SD_DATA
    mov si, ax
    mov di, PC_SECTOR
    call sd_copy
    jmp .ok
.write:
    ; Remove any old copy before writing. A lost commit reply leaves the
    ; on-card value uncertain. Only a confirmed write enters the FIFO.
    mov byte [es:SD_OPERATION], SD_WRITE
    mov di, SD_TAGS
    mov cx, SD_SLOTS
    repne scasw
    jne .miss
    mov word [es:di-2], 0FFFFh
.miss:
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
    push bx
    mov al, [es:SD_OPERATION]
    call sd_request
    pop bx
    jnc .received
    ; Only explicit Invalid from a legacy module permits renegotiation.
    ; Never retry a timeout, CRC failure or card error as another format.
    cmp al, SD_INVALID
    jne .failed
    cmp byte [es:SD_OPERATION], SD_PACKED
    jne .failed
    mov byte [es:SD_READ_MODE], SD_READ
    mov byte [es:SD_OPERATION], SD_READ
    jmp .request
.received:
    ; Publish only a fully received and CRC-checked sector. FIFO victim is
    ; a byte offset into the word tags, so offset * 256 indexes the data.
    mov di, [es:SD_VICTIM]
    mov ax, di
    xchg al, ah
    add ax, SD_DATA
    push di
    mov di, ax
    mov si, PC_SECTOR
    call sd_copy
    pop di
    mov [es:SD_TAGS + di], bx
    add di, 2
    cmp di, 2 * SD_SLOTS
    jb .save
    xor di, di
.save:
    mov [es:SD_VICTIM], di
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_READY
    cmp byte [es:BIOS_STATE_BASE + SMART_VIDEO], 0
    jne .ok
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_IDLE
.ok:
    mov byte [es:PC_ERROR], 0
    clc
    jmp short .done
.failed:
    push ax
    call sd_invalidate
    pop ax
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_IDLE
    mov byte [es:BIOS_STATE_BASE + SMART_SETTLE], 0
    cmp al, SD_PROTECTED
    jne .check_write
    mov byte [es:PC_ERROR], 3
    jmp short .fail
.check_write:
    cmp al, SD_WRITE_ERR
    jne .bad
    mov byte [es:PC_ERROR], 20h
    jmp short .fail
.bad:
    mov byte [es:PC_ERROR], 80h
.fail:
    stc
.done:
    pop bx
    pop di
    ret
