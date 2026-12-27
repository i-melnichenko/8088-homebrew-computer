; Smart IO rev 1.0, C0h. SD reply in the existing PC_SECTOR buffer.
; DS=ROM, ES=runtime bank. Never use application SS for BIOS data.
SD_CHECK      equ 0
SD_LIST       equ 1
SD_WRITE      equ 4
SD_CONFIG     equ 5
SD_WRITE_B    equ 7
SD_PACKED_B   equ 8
SD_HARD       equ 9
SD_DRIVE_C    equ 2             ; in the upper byte of an SD_CONFIG argument
SD_C_TAG      equ 0200h         ; upper address word of C: drive 2, LBA bits 23..16
SD_B_TAG      equ 1000h         ; bit 12 distinguishes B in cache and write CRC
SD_RO         equ 1
SD_RW         equ 2
SD_MISSING    equ 3
SD_PACKED     equ 11
SD_PROTECTED  equ 7
; Smart IO service records. Their argument lies outside both images.
NET_STATUS    equ 12
NET_COMMAND   equ 13
NET_CATALOG   equ 14
NET_CLOCK     equ 15
NET_CLOCK_PENDING equ 13
NET_MARKER    equ 0F57h
NET_STATUS_SIZE  equ 64
NET_COMMAND_SIZE equ 98
NET_CATALOG_SIZE equ 1 + 12 * 34
NET_CLOCK_SIZE equ 12
SD_WRITE_ERR  equ 8
SD_MAX        equ 16
SD_NAME       equ 17
SD_RECORD     equ 1 + SD_NAME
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

; AL=two digits of the argument. CF=timeout. Clobbers AX, CX, DX.
sd_digits:
    push ax
    mov cl, 4
    shr al, cl
    or al, 20h
    mov ah, 0A2h
    call smart_fast_exchange
    pop ax
    jc .done
    and al, 0Fh
    or al, 30h
    mov ah, 0A3h
    jmp smart_fast_exchange
.done:
    ret

; Fold BX into the CRC, low byte first. Clobbers AX, DX.
sd_crc_word:
    mov al, bl
    SD_CRC
    mov al, bh
    SD_CRC
    ret

; AL=operation, BX=argument. For floppy sectors bit 12 selects B and
; participates in the write CRC, only the 12-bit LBA goes on the wire. C has
; SD_HIGH:BX, 28 bits on the wire and in the CRC.
; CF=error, AL=status (0=transport).
sd_request:
    cmp word [es:SD_HIGH], 0
    jne .operation
    test bx, SD_B_TAG
    jz .operation
    cmp al, SD_PACKED
    je .packed_b
    mov al, SD_WRITE_B
    jmp short .operation
.packed_b:
    mov al, SD_PACKED_B
.operation:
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
    mov ax, [es:SD_HIGH]
    test ax, ax
    jz .address
    mov cl, 4
    shr ax, cl                     ; drive and bits 23..20
    call sd_digits
    jc .error
    mov ah, [es:SD_HIGH]
    mov al, bh
    mov cl, 4
    shr ax, cl                     ; bits 19..12
    call sd_digits
    jc .error
.address:
    mov ax, bx
    mov cl, 4
    shr ax, cl                     ; bits 11..4
    call sd_digits
    jc .error
    mov al, bl
    and al, 0Fh
    or al, 40h
    mov ah, 50h
    cmp byte [es:SD_OPERATION], SD_CHECK
    jne .status_wait
    mov ah, 0D0h                   ; the last reply, as after a write
.status_wait:
    call sd_status_wait
    jc .error
    or al, al
    jnz .status
    mov al, [es:SD_OPERATION]
    cmp al, SD_CHECK
    je .checked                    ; no data phase, CF=0
    cmp al, SD_WRITE
    je .write
    cmp al, SD_WRITE_B
    je .write
    cmp al, NET_COMMAND
    je .write
    cmp al, SD_PACKED
    je sd_packed
    cmp al, SD_PACKED_B
    je sd_packed
    call sd_record_size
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
.checked:
    ret
.write:
    ; Bind the sector to its little-endian address. Wait for an exact echo
    ; of each nibble, then explicitly commit the complete checked frame.
    mov si, 0FFFFh
    call sd_crc_word
    mov bx, [es:SD_HIGH]
    test bx, bx
    jz .payload
    call sd_crc_word
.payload:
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
    cmp byte [es:SD_OPERATION], NET_COMMAND
    jne .sector
    cmp di, PC_SECTOR + NET_COMMAND_SIZE
    jmp short .limit
.sector:
    cmp di, PC_SECTOR + 512
.limit:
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

; AL=operation -> CX=bytes in its record. CF=1 for anything but a record.
sd_record_size:
    mov cx, SD_RECORD * 2
    cmp al, SD_CONFIG
    je .found
    mov cx, SD_CATALOG
    cmp al, SD_LIST
    je .found
    mov cx, NET_STATUS_SIZE
    cmp al, NET_STATUS
    je .found
    mov cx, NET_COMMAND_SIZE
    cmp al, NET_COMMAND
    je .found
    mov cx, NET_CATALOG_SIZE
    cmp al, NET_CATALOG
    je .found
    mov cx, NET_CLOCK_SIZE
    cmp al, NET_CLOCK
    je .found
    mov cx, HD_SIZE + SD_NAME
    cmp al, SD_HARD
    je .found
    stc
.found:                              ; equal operands clear CF
    ret

; One foreground request. ES=bank, AL and BX as in sd_request. Finish a key
; or a discovery exchange already in flight, F6h would overwrite its reply.
; Success leaves an open video session ready for the next keyboard poll.
; Otherwise the next poll restarts the session.
; CF=error, AL=status. Clobbers AX/BX/CX/DX/SI/DI.
sd_exchange:
    cmp byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_IDLE
    je .request
    push ax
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
    pop ax
.request:
    call sd_request
    mov byte [es:BIOS_STATE_BASE + SMART_SETTLE], 0
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_IDLE
    jc .failed
    cmp byte [es:BIOS_STATE_BASE + SMART_SESSION], SMART_DISPLAY
    jne .ok
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_READY
.ok:
    clc
    ret
.failed:
    ; The module may have no clock. Keep its video session and replace
    ; the 5xh status in U8 before 60h can mistake it for a key.
    cmp byte [es:SD_OPERATION], NET_CLOCK
    jne .error
    cmp byte [es:BIOS_STATE_BASE + SMART_SESSION], SMART_DISPLAY
    jne .error
    push ax
    mov bx, (SMART_CONTROL << 8) | SMART_PARK
    call smart_word
    pop ax
    jc .error
    mov byte [es:BIOS_STATE_BASE + SMART_PHASE], SMART_READY
.error:
    stc
    ret

; ES=bank. Check both records of an SD_CONFIG reply before publishing either.
; Another image, or a drive that gained or lost its image, is a disk change.
; A new access mode is not. CF=1 if malformed. Clobbers AX/BX/CX/SI/DI.
sd_publish:
    mov si, PC_SECTOR
    call .validate
    jc .done
    mov si, PC_SECTOR + SD_RECORD
    call .validate
    jc .done
    push ds
    push es
    pop ds
    mov si, PC_SECTOR
    mov di, SD_DRIVES
    xor bx, bx
.record:
    lodsb
    ; Separate the wire format from access before publishing the legacy
    ; INT 60h records. A different capacity also signals a disk change.
    mov ah, al
    and al, 0Fh
    mov [si-1], al
    mov cl, 4
    shr ah, cl
    mov cx, SD_NAME
    inc di
    cmp ah, [SD_MEDIA+bx]
    mov [SD_MEDIA+bx], ah
    jne .changed
    call .ready
    mov ah, al
    mov al, [di-1]
    call .ready
    cmp al, ah
    jne .changed
    repe cmpsb
    je .same
.changed:
    mov byte [PC_CHANGED+bx], 1
.same:
    add si, cx                       ; past the rest of both names
    add di, cx
    inc bx
    cmp bl, 2
    jb .record
    mov si, PC_SECTOR
    mov di, SD_DRIVES
    mov cx, SD_RECORD                ; words, so both records
    rep movsw
    pop ds
    clc
.done:
    ret
.ready:                              ; AL=mode -> FFh if readable, else 0
    dec al
    cmp al, SD_RW
    sbb al, al
    ret
.validate:
    mov al, [es:si]
    cmp al, SD_MISSING
    jbe .mode
    cmp al, 22h                      ; 11h/12h (360 KB), 21h/22h (720 KB)
    ja .invalid
    and al, 0Fh
    dec al
    cmp al, SD_RW
    jae .invalid
.mode:
    cmp byte [es:si+SD_NAME], 0
    jne .invalid
    cmp byte [es:si], 0
    je .valid
    mov bx, 1
.char:
    mov al, [es:si+bx]
    test al, al
    jz .end
    cmp al, 32
    jb .invalid
    cmp al, 126
    ja .invalid
    inc bx
    jmp short .char
.end:
    cmp bx, 2                        ; at least one character
    ret
.invalid:
    stc
    ret
.valid:
    clc
    ret

; ES=bank. CF=1 with AL=status on error. Only CF=0 and HD_MODE=0 mean empty.
; Clobbers AX/BX/CX/DX/SI/DI.
hd_query:
    xor bx, bx
    mov al, SD_HARD
    call sd_exchange
    mov byte [es:HD_MODE], 0
    jc .done
    push ds
    push es
    pop ds
    mov si, PC_SECTOR
    mov di, HD_TABLE
    mov cx, HD_SIZE / 2
    rep movsw
    mov al, [HD_TABLE + 15]
    mov di, HD_MODE
    stosb
    mov cl, SD_NAME
    rep movsb
    pop ds
.done:
    ret

; ES=bank -> AL=1 if C can be read, else 0, and ZF.
hd_present:
    mov al, [es:HD_MODE]
    call sd_publish.ready
    and al, 1
    ret

; ES=bank. An outgoing network command can hold a password. Erase it from the
; shared buffer after every transfer and after Reset. Preserves AX.
net_wipe:
    push ax
    mov di, PC_SECTOR
    xor ax, ax
    mov cx, NET_COMMAND_SIZE / 2
    rep stosw
    pop ax
    ret

; BL=data, CF=timeout. Clobbers AX, CX, DX. Same fast double sample as the display driver.
sd_send_byte:
    mov al, bl
    mov cl, 4
    shr al, cl
    mov ah, al
    or al, 20h
    or ah, 0B0h
    call smart_fast_exchange
    jc .done
    mov al, bl
    and al, 0Fh
    mov ah, al
    or al, 30h
    or ah, 0C0h
    jmp smart_fast_exchange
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
    cmp byte [es:BIOS_STATE_BASE + SMART_SESSION], SMART_DISPLAY
    jne .ok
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
SD_SLOTS equ 48
SD_DATA equ FLASHER_BASE
; The text page of pc/console.inc follows, relative to the BIOS state.
TEXT_PAGE equ SD_DATA + SD_SLOTS * 512 - BIOS_STATE_BASE
TEXT_ROW equ 80 * 2                  ; bytes, also in 40 columns
TEXT_TOP equ TEXT_PAGE + VIDEO_ROWS * TEXT_ROW
TEXT_END equ TEXT_TOP + 1
SD_REUSED equ BIOS_STATE_BASE + TEXT_END ; a flag per slot
SD_REUSED_END equ SD_REUSED + SD_SLOTS
SD_FILES equ 33                      ; first LBA after the FATs and the root directory
HD_FILES equ 63 + 1 + 2 * 256 + 32   ; the same for a first partition with FAT16
%if UI_FIRST_ROW + SD_MAX >= UI_BOTTOM
    %error The image list must fit without paging
%endif
%if SD_DATA + SD_SLOTS * 512 > SRAM_STACK_BOTTOM || SD_TAGS + 2 * SD_SLOTS > SD_DRIVES || SD_DRIVES + 3 * SD_RECORD > RT_RING || SD_HIGHS + 2 * SD_SLOTS > HD_TABLE
    %error SD cache exceeds reserved BIOS memory
%endif

; ES=runtime bank. Clobbers AX, CX, DI.
sd_invalidate:
    mov di, SD_HIGHS
    mov cx, SD_SLOTS
    mov ax, 0FFFFh
    rep stosw
    inc ax
    mov [es:SD_VICTIM], ax
    mov di, SD_REUSED
    mov cx, SD_SLOTS / 2
    rep stosw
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

; DX:AX=sector, BL=1 read, 2 write, 3 check without data. DX=0 selects a floppy
; with a drive-tagged LBA in AX, DX=SD_C_TAG + LBA bits 23..16 selects C.
; Caller has checked the range on C and write permission. Clobbers AX, CX, DX, SI.
sd_sector:
    push di
    push bx
    mov [es:SD_HIGH], dx
    test dx, dx
    jnz .operation
    mov di, ax
    and di, ~SD_B_TAG
    cmp di, 2880
    jae .bad
.operation:
    cmp bl, 2
    mov bx, ax
    je .write
    ja .check
    cmp byte [es:PC_SD_BOOT], 0
    je .read
    mov byte [es:PC_SD_BOOT], 0
    test bx, bx
    jz .ok                          ; mount already checked sector zero
.read:
    mov byte [es:SD_OPERATION], SD_PACKED
    call .find
    jne .miss
    mov ax, di
    mov cx, SD_FILES
    test dx, dx
    jz .floppy
    mov cx, HD_FILES
    test dl, dl
    jnz .copy
    jmp short .compare
.floppy:
    and bx, ~SD_B_TAG
.compare:
    cmp bx, cx
    jae .copy
    shr di, 1
    mov byte [es:SD_REUSED + di], 1
.copy:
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
    call .find
    jne .miss
    mov word [es:SD_HIGHS + di], 0FFFFh
.miss:
    push bx
    mov al, [es:SD_OPERATION]
    call sd_exchange
    pop bx
    jc .failed
    ; Publish only a fully received and CRC-checked sector. FIFO victim is
    ; a byte offset into the word tags, so offset * 256 indexes the data.
    ; FAT and directory sectors that were read again stay for another round.
    mov di, [es:SD_VICTIM]
.victim:
    mov si, di
    shr si, 1
    shr byte [es:SD_REUSED + si], 1  ; clear the flag, CF=its value
    jnc .replace
    add di, 2
    cmp di, 2 * SD_SLOTS
    jb .victim
    xor di, di
    jmp .victim
.replace:
    mov ax, di
    xchg al, ah
    add ax, SD_DATA
    push di
    mov di, ax
    mov si, PC_SECTOR
    call sd_copy
    pop di
    mov [es:SD_TAGS + di], bx
    mov ax, [es:SD_HIGH]
    mov [es:SD_HIGHS + di], ax
    add di, 2
    cmp di, 2 * SD_SLOTS
    jb .save
    xor di, di
.save:
    mov [es:SD_VICTIM], di
.ok:
    mov byte [es:PC_ERROR], 0
    clc
    jmp short .done
; DX:BX=sector -> ZF=1 and DI=byte offset of its tag. Clobbers AX, CX.
.find:
    mov ax, bx
    mov di, SD_TAGS
    mov cx, SD_SLOTS
.next:
    repne scasw                     ; without slots left ZF stays clear
    jne .absent
    cmp dx, [es:di + SD_HIGHS - SD_TAGS - 2]
    jne .next
    lea di, [di - SD_TAGS - 2]
.absent:
    ret
.check:
    mov al, SD_CHECK
    call sd_exchange
    jnc .ok
.failed:
    push ax
    call sd_invalidate
    pop ax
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
    mov word [es:SD_HIGH], 0        ; keeps CF
    pop bx
    pop di
    ret
