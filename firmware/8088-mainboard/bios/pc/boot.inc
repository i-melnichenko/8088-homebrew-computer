PC_WARM_FLAG equ 1234h

; Ctrl+Alt+Del may arrive while pumping a disk transfer or sending video.
; Finish the BIOS call (or reach an idle INT 16h wait) before abandoning
; the guest stack. Never restart inside a timer callback or a nested ROM call.
pc_warm_check:
    cmp byte [es:DBG_TIMER], 0
    jne .later
    cmp word [bp + 4], ROM_SEGMENT
    jne pc_warm_restart
.later:
    ret

pc_warm_restart:
    cli
    xor ax, ax
    mov es, ax
    mov word [es:0472h], PC_WARM_FLAG
    jmp 0FFFFh:0000h

; Reset vector, IF=DF=0, DS=ROM, ES=0. Only trust a warm flag left by a
; booted machine. Until the relocated BIOS bank is checked there is no stack.
pc_warm_start:
    cmp word [es:BIOS_BANK_SIGNATURE], 0B105h
    jne ram_detect
    mov bx, [es:BIOS_BANK_POINTER]
    mov ax, bx
    and ax, 1FFFh
    cmp ax, 1000h                    ; 1000h, 3000h, ... 9000h
    jne ram_detect
    cmp bx, (RAM_END >> 4) - 1000h
    ja ram_detect
    mov es, bx
    cmp word [es:PC_MOUNTED], 0101h  ; mounted and PC_MODE
    jne ram_detect
    cmp byte [es:BIOS_STATE_BASE + OS_RUNNING], 1
    jne ram_detect
    xor ax, ax
    mov ss, ax
    mov sp, 7C00h
    ; Rebuild the IVT and BDA, consuming the flag. Keep the clock and the
    ; existing 32 KiB reservation, even if a guest reduced INT 12h memory.
    push word [ss:046Ch]
    push word [ss:046Eh]
    mov dl, [ss:0470h]
    call api_vectors
    mov [es:0470h], dl
    pop word [es:046Eh]
    pop word [es:046Ch]
    mov [es:BIOS_BANK_POINTER], bx
    mov ax, bx
    mov cl, 6
    shr ax, cl
    add ax, 32
    mov [es:0413h], ax
    call runtime_vectors
    mov es, bx
    xor ax, ax
    mov [es:PC_PENDING], al
    mov [es:PC_SD_BOOT], al
    mov [es:PC_LAST], ax
    mov [es:PC_CACHE_VALID], al
    mov [es:PC_BOOT_VALID], al
    ; Keep framed RX and the last keyboard ACK for boardctl retries.
    cmp [es:BIOS_STATE_BASE + API_HOST_MODE], al
    jne .framed
    mov [es:RT_HEAD], ax             ; head and tail
    mov [es:RT_LOST], al
    call monitor_wait_tx_empty
    call uart_initialize
.framed:
    LOAD_STATE ax
    mov es, ax
    xor ax, ax
    mov [es:WARM_PENDING], al
    mov [es:DBG_PENDING], al
    mov [es:DBG_BUSY], ax            ; busy and stepping
    mov [es:DBG_TIMER], al
    mov [es:TERMINAL_COUNT], al
    mov [es:TERMINAL_VALID], al
    mov [es:SMART_PHASE], al         ; video_boot opens a new session
    mov [es:SMART_SESSION], al
    mov [es:SMART_RECORD], al
    call smart_irq_reset
    call api_console_reset
    call runtime_resume              ; restore PIC and PIT before disk boot
    jmp pc_boot

pc_boot_interrupt:
    cli
    xor ax, ax
    mov ds, ax
    mov ss, ax
    mov sp, 7C00h
    jmp pc_boot

; Reserve the upper 32 KiB of contiguous RAM and move live BIOS state there.
; The entire used half-bank, including the current monitor stack, is copied.
pc_boot:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov ax, [0413h]
    cmp ax, 96
    jb .failed
    LOAD_BANK dx
    test dx, dx
    jnz .relocated
    sub ax, 32
    mov [0413h], ax
    sub ax, 32
    mov cl, 6
    shl ax, cl
    mov es, ax
    mov si, 8000h
    mov di, si
    mov cx, 4000h
    rep movsw
    mov [BIOS_BANK_POINTER], ax
    mov ss, ax                  ; same SP, copied return frames
.relocated:
    mov ax, cs
    mov ds, ax
    LOAD_STATE ax
    mov es, ax
    mov byte [es:OS_RUNNING], 1
    call pc_text_clear
    RUNTIME_ENTER
    mov byte [es:PC_MODE], 1
    mov bx, 0221h                  ; COM1, 80x25 color text, UART A only
    cmp byte [es:PC_SD], 0
    jne .card
    mov byte [es:HD_MODE], 0
    jmp short .disk_ready
.card:
    or bl, 40h                     ; two microSD drives, even if B is empty
    call sd_invalidate
.disk_ready:
    mov word [es:PC_CHANGED], 0    ; the OS has not seen any disk yet
    ; A guest can eject A. With no boot drive, return to POST for Setup
    ; before enabling interrupts or requesting sector zero.
    call pc_boot_source
    mov cl, al
    RUNTIME_LEAVE
    jc ram_detect
    call pc_geometry               ; DL=0 for the diskette table, even on C
    add di, PC_DPT
    xor ax, ax
    mov ds, ax
    mov [0410h], bx
    mov [0475h], cl                 ; number of hard disks
    mov [1Eh * 4], di               ; drive A, DOS leaves its own copy here
    mov [1Eh * 4 + 2], cs
    mov word [41h * 4], HD_TABLE
    mov ax, [BIOS_BANK_POINTER]
    mov [41h * 4 + 2], ax
    mov ax, cs
    mov ds, ax
    call runtime_api_enable
    ; Publish the first disk request before pumping frames for video.
    xor ax, ax
    call pc_read_sector
    jc .failed
    push es
    push ds
    LOAD_BANK ax
    mov ds, ax
    xor ax, ax
    mov es, ax
    mov si, PC_SECTOR
    mov di, 7C00h
    mov cx, 256
    rep movsw
    pop ds
    cmp word [es:7DFEh], 0AA55h
    pop es
    jne .failed
    push dx                         ; hand off the drive we actually read
    call video_boot
    call pc_lcd_status
    ; PC_SECTOR is free now. Allow a short grace period for DHCP/SNTP
    ; only when the module explicitly reports a pending synchronization.
    RUNTIME_ENTER
    mov byte [es:PC_CLOCK_SET], 0
    mov bp, 10
.clock:
    call pc_read_clock
    jnc .ready
    cmp al, NET_CLOCK_PENDING
    jne .ready
    dec bp
    jz .ready
    mov cx, 250
    call runtime_delay
    jmp short .clock
.ready:
    RUNTIME_LEAVE
    cli
    pop dx
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov word [2*4], debug_nmi
    mov [2*4+2], cs
    mov ss, ax
    mov sp, 7C00h
    test dx, dx
    jz .jump
    mov dx, 80h
.jump:
    sti
    jmp 0000h:7C00h
.failed:
    mov ax, cs
    mov ds, ax
    LOAD_STATE ax
    mov es, ax
    ; A failed read can leave a stale screen and no live video session.
    call video_boot
    call pc_lcd_boot_error
    mov si, pc_boot_error
.print:
    lodsb
    test al, al
    jz .failure_wait
    push ds
    call pc_put                     ; display, UART and text page, returns DS=0
    pop ds
    jmp short .print
.failure_wait:
    call runtime_pump
    call smart_keyboard_step
    call keyboard_take               ; no guest to drain ordinary keys
    cmp byte [es:WARM_PENDING], 0
    je .failure_wait
    jmp pc_warm_restart              ; no interrupt frame at this idle point

; ES=bank -> AL=hard disk count, CF=1 if no boot drive is available.
; DX=0 for A or no drive, SD_C_TAG for C. Only an empty A permits C.
pc_boot_source:
    call hd_present
    xor dx, dx
    cmp byte [es:PC_SD], 0
    je .done
    cmp byte [es:SD_DRIVES], SD_MISSING
    jae .none
    cmp byte [es:SD_DRIVES], 0
    jne .done
    test al, al
    jz .none
    mov dh, SD_C_TAG >> 8
.done:
    clc
    ret
.none:
    stc
    ret

pc_boot_error: db 13, 10, 'BOOT FAILED - check disk image', 13, 10
               db 'Ctrl+Alt+Del to retry', 13, 10, 0

