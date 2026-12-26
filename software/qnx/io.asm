; Board I/O for the real-mode os.2.21pcat on the 1993 QNX 2.21 floppy.
; Each record has a raw disk offset, length and replacement bytes. Assemble
; branches at their actual offset in the selected QNX task. All modified
; runs in the packed kernel must be literal bytes (checked by the builder).
BITS 16
CPU 8086

%macro patch 4                   ; name, disk offset, IP, available bytes
    %push region
    %assign %$limit %4
    section .%1 align=1 vstart=(%3 - 6)
    dd %2
    dw %$end - %$start
%$start:
%endmacro

%macro endpatch 0
%$end:
    times - (($ - %$start) > %$limit) db 0  ; reject oversized replacements
    %pop
%endmacro

; The loader uses 3FB00h and unpacks via a stack at 5800:7FFCh.
; Reject boards with less than four contiguous 128 KiB banks before
; relocating anything. This floppy starts at LBA 0, with no partition bias.
patch memory, 0x64, 0x7c64, 0x35
need_ram: db 'QNX needs 512K', 13, 10, 0
.wait:
    mov ah, 1
    int 16h
    jmp .wait
    times 0x1c - ($ - need_ram) db 0
    int 12h
    cmp ax, 512 - 32
    jae short 0x7c99
    mov si, need_ram
.print:
    lodsb
    test al, al
    jz .wait
    mov ah, 0eh
    int 10h
    jmp .print
endpatch

; Keep the ROM's INT 1Ch return stub. The stock pointer into the loader
; becomes invalid when the unpacker moves the kernel over 3000:FFEA.
patch tick_hook, 0xb9, 0xfeb9, 2
    jmp short 0xfec5
endpatch

; Keep the BIOS PIC mask (IRQ4 and any verified Smart IO keyboard IRQ)
; across handoff. The loader and task both run with interrupts disabled.
patch handoff, 0x145, 0xff45, 4
    cli
    times 3 nop
endpatch

; Replace the PC video spinner with one dot per 16 sectors on both consoles.
patch progress, 0x1d6, 0xffd6, 20
    test al, 15
    jnz .done
    push ax
    mov ax, 0e2eh
    int 10h
    pop ax
.done:
    ret
endpatch

patch task_mask, 0x1e391, 0x81, 4
    times 4 nop
endpatch

; Pump host requests at each 16 KiB rebase during the long unpack on an
; 8088. The original code reloads AX. INT 16h/01h leaves queued keys intact.
patch unpack_call, 0x1e475, 0x65, 3
    call 0xc6
endpatch
patch unpack_poll, 0x1e4d6, 0xc6, 0x3a
    mov ah, 1
    int 16h
    jmp short 0x9d
endpatch

; The XT startup path skips the slave PIC setup at 0107h..013Dh.
; IRQ0 saves AX, BP, BX, CX, DX, DS, AX with DS = task. Keep ticking but
; defer scheduling while the ROM services a foreground call. Otherwise
; another QNX task could reenter the disk, UART or Smart IO state machine.
patch defer, 0x1e517, 0x107, 0x37
    mov bp, sp
    cmp word [bp + 16], 0f800h   ; interrupted CS
    je .busy
    xor ax, ax
    xchg ax, [pending_cx]
    or cx, ax
    xor ax, ax
    xchg ax, [pending_dx]
    or dx, ax
    jz .check_cx
    jmp 0x420                    ; wake blocked tasks
.check_cx:
    or cx, cx
    jnz .wake
    jmp 0x3d2                    ; normal timeslice check
.wake:
    jmp 0x420
.busy:
    or [pending_cx], cx
    or [pending_dx], dx
    jmp 0x40e                    ; restore interrupted context
pending_cx: dw 0
pending_dx: dw 0
endpatch

; The BIOS can already be waiting for a Smart IO edge on IRQ1. Keep
; INT 09h in ROM even before dev starts, skipping the kernel's dummy ISR.
patch keep_irq1, 0x1e558, 0x148, 2
    jmp short 0x152
endpatch

; Keep the QNX 20 Hz divisor with the board's PIT mode 2. QNX saved the
; previous IRQ0 as INT 48h. Let it update BIOS timeouts and send the EOI.
patch pit, 0x1e6dd, 0x2cd, 2
    mov al, 34h
endpatch
patch timer, 0x1e7a6, 0x396, 4
    int 48h
    nop
    nop
endpatch
patch schedule, 0x1e7da, 0x3ca, 8
    jmp 0x107
endpatch

; fsys has already selected ES:DI and recorded its device tables. Skip
; CMOS, DMA and FDC probing, publish the geometry of BIOS drive A:.
patch floppy, 0x2dd9d, 0x6bc4, 0x6d37 - 0x6bc4
    mov word [bp-4], 0
    mov word [es:di+4], 2880
    mov word [es:di+6], 36
    mov byte [es:di+8], 18
    jmp 0x6d37
endpatch

; Shared single-sector and multi-sector transfer. Leave QNX block and
; extent handling intact. fsys passes the far buffer on its stack and
; stores already translated CHS in DS. Return AX = 0 or -1.
enter_proc equ 0xa7             ; saves BP/BX/CX/DX/SI/DI, sets BP
leave_proc equ 0xb2             ; restores them and returns near
drive      equ 0x8a37
head       equ 0x8a39
cylinder   equ 0x8a3b
sector     equ 0x8a45
writing    equ 0x8a49
byte_count equ 0x8a5f

patch transfer, 0x2e476, 0x728d, 0x73ba - 0x728d
    call enter_proc
    push es
    les bx, [bp+0eh]
    mov dl, [drive]
    mov dh, [head]
    mov ch, [cylinder]
    mov cl, [sector]
    mov ax, [byte_count]
    mov al, ah
    shr al, 1                   ; byte count / 512
    mov ah, [writing]
    add ah, 2                   ; INT 13h read or write
    int 13h
    pop es
    sbb ax, ax
    jmp leave_proc
endpatch

patch format, 0x2e5a3, 0x73ba, 4
    mov ax, -2                  ; track format unsupported
    ret
endpatch
patch motor, 0x2e9e5, 0x77fc, 3
    xor ax, ax
    ret
endpatch

; dev: COM1 belongs to the ROM even when no serial terminal is attached.
patch serial, 0x326c6, 0x3622, 3
    xor ax, ax
    ret
endpatch

; Give idle a private software interrupt for ASCII in AL. Leave the IRQ1
; vector and PIC mask alone and skip the PC keyboard controller setup.
idle_key_int equ 61h
patch key_vector, 0x3279d, 0x36f9, 0x370d - 0x36f9
    mov [es:idle_key_int * 4], bx
    mov [es:idle_key_int * 4 + 2], cs
    sti
    jmp short 0x3722
endpatch
patch keyboard, 0x328bd, 0x3819, 0x2a
    push ax
    push bx
    push dx
    push ds
    push es
    push cs
    pop ds
    push cs
    pop es
    cmp al, 8
    jne .enqueue
    mov al, 7fh                 ; QNX erase
.enqueue:
    mov bx, [0x8433]            ; active terminal
    mov byte [0x577f], 0        ; plain character
    call 0x3d3e
    or word [bx+0x20], 80h
    mov byte [0x841c], 1
    jmp 0x3959                  ; software interrupt needs no PIC EOI
endpatch

; Keep INT 10h in ROM. No PC speaker or memory-mapped display.
patch video, 0x3306b, 0x3fc6, 2
    jmp short 0x3fd2
endpatch
patch speaker, 0x3308f, 0x3fea, 2
    jmp short 0x3ffc
endpatch
patch console, 0x33129, 0x4084, 0x412f - 0x4084
    call enter_proc
    mov ax, [bp+0eh]
    cmp ah, 0ffh                ; ignore virtual console selection
    je .done
    cmp al, 12
    jne .print
    mov ax, 3
    int 10h
    jmp .done
.print:
    mov ah, 0eh
    xor bx, bx
    int 10h
.done:
    jmp leave_proc
endpatch

; Run cooperative BIOS polling in idle's own context, outside all ISRs.
patch idle, 0x34bf1, 0x85, 0x25
    mov sp, 02c0h
    sti
.poll:
    mov ah, 1
    int 16h
    jz .poll
    xor ah, ah
    int 16h
    or al, al
    jz .poll
    int idle_key_int
    jmp .poll
endpatch
