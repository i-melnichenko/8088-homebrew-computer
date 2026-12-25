; F12 debugger for the booted OS. The monitor/flasher own this space
; before relocation. SS:BP is the same interrupt frame as API_SAVE.
DBG_DATA      equ 0F800h - BIOS_STATE_BASE
DBG_TOP       equ SRAM_STACK_BOTTOM - BIOS_STATE_BASE
DBG_MODE      equ DBG_DATA + 28
DBG_EDIT      equ DBG_DATA + 29
DBG_SEG       equ DBG_DATA + 30
DBG_OFF       equ DBG_DATA + 32
DBG_CODE      equ DBG_DATA + 34       ; validity mask, eight bytes at CS:IP
DBG_END       equ DBG_CODE + 11*9     ; followed by ten rows of memory
DBG_SS        equ DBG_END
DBG_SP        equ DBG_SS + 2
DBG_BP        equ DBG_SP + 2
DBG_VECTOR    equ DBG_BP + 2
DBG_IF        equ DBG_VECTOR + 4
DBG_ORIGINAL  equ DBG_IF + 2
DBG_CONFIRM   equ 4
DBG_NO_STEP   equ 8
DBG_WAIT      equ 16
DBG_TRAP      equ 32
DBG_RESTART   equ 64                 ; confirmation choice, Cancel when clear
DBG_RESUME    equ 16h                ; F5
%if SD_DATA + SD_SLOTS * 512 > DBG_DATA + BIOS_STATE_BASE || DBG_ORIGINAL + 4 + 768 > DBG_TOP
    %error debugger overlaps SD cache or leaves insufficient stack
%endif

; main.asm binds one debug_driver_* implementation. DS=ROM, ES=state.
; available: ZF=ready, preserve registers, no I/O on the guest stack.
; begin/draw/key/step/resume: CF=error. draw receives DBG_DATA..DBG_END-1
; and may leave a poll token in BL for key. key returns AL=0 (idle) or
; a command. step prepares one guest instruction, then INT 1 redraws
; without another begin. abort must also handle a partially opened session.
; These private-stack calls may change general registers, preserving
; DS, ES, SS:SP and DF=0. reset shuts down the driver and returns with IF=0.

; ES=BIOS state. Queue a break from a key or interrupt without doing I/O.
; Preserves all registers. ZF=1 if accepted. Repeated requests coalesce.
debug_request:
    cmp byte [es:OS_RUNNING], 1
    jne .done
    cmp byte [es:DBG_BUSY], 0
    jne .done
    cmp byte [es:DBG_STEPPING], 0
    jne .done
    mov byte [es:DBG_PENDING], 1
.done:
    ret

; A break inside a BIOS transaction waits for the interrupted API to
; return. INT 16h/AH=00h has its own safe point while idle.
debug_nmi:
    API_SAVE
    call debug_request
    jne api_restore
    xor al, al
    call debug_enter
    jmp api_restore

; INT 1 is borrowed for exactly one instruction. Restore its owner even
; if the display disappeared between the step request and the trap.
debug_trap:
    API_SAVE
    xor ax, ax
    mov ds, ax
    mov ax, [es:DBG_VECTOR]
    mov [4], ax
    mov ax, [es:DBG_VECTOR+2]
    mov [6], ax
    and word [ss:bp+6], 0FCFFh
    mov ax, [es:DBG_IF]
    or [ss:bp+6], ax
    mov byte [es:DBG_STEPPING], 0
    mov al, DBG_TRAP
    call debug_enter
    jmp api_restore

; IF=0, ES=relocated state. Return with BP and the guest frame intact.
debug_enter:
    test al, DBG_TRAP                 ; already stopped at an instruction boundary
    jnz .check
    cmp word [ss:bp+4], ROM_SEGMENT
    je .later
    cmp byte [es:DBG_TIMER], 0
    jne .later
.check:
    mov byte [es:DBG_PENDING], 0
    cmp byte [es:OS_RUNNING], 1
    jne .later
    call debug_driver_available
    jne .later
    cmp byte [es:DBG_BUSY], 0
    jne .later
    cmp byte [es:DBG_STEPPING], 0
    je .start
.later:
    ret
.start:
    mov byte [es:DBG_BUSY], 1
    test al, DBG_TRAP
    jz .save
    mov ah, [es:DBG_MODE]             ; keep following the selected register pair
    and ah, 3
    or al, ah
.save:
    mov [es:DBG_MODE], al
    mov byte [es:DBG_EDIT], 0
    mov [es:DBG_SS], ss
    mov [es:DBG_SP], sp
    mov [es:DBG_BP], bp
    mov ax, es
    mov dx, ss
    mov ss, ax
    mov sp, DBG_TOP
    mov ds, dx
    lea si, [bp-16]
    mov di, DBG_DATA
    mov cx, 12                       ; ES DS DI SI DX CX BX AX BP IP CS FLAGS
    rep movsw
    lea ax, [bp+8]
    stosw                            ; SP before interrupt
    mov ax, dx
    stosw
    push cs
    pop ds
    call runtime_enable
    test byte [es:DBG_MODE], DBG_TRAP
    jnz .instruction

    call debug_driver_begin
    jc .failed
.instruction:
    mov di, DBG_CODE
    mov si, [es:DBG_DATA+18]
    mov ds, [es:DBG_DATA+20]
    call debug_row
    push cs
    pop ds
    call debug_can_step
    mov al, [es:DBG_MODE]
    and al, 3
    cmp al, 1
    je .stack
    cmp al, 2
    je .code
    cmp al, 3
    je .extra
.memory:
    xor al, al
    mov dx, [es:DBG_DATA+2]          ; DS:SI
    mov bx, [es:DBG_DATA+6]
    jmp short .select
.stack:
    mov al, 1
    mov dx, [es:DBG_DATA+26]         ; SS:SP
    mov bx, [es:DBG_DATA+24]
    jmp short .select
.code:
    mov al, 2
    mov dx, [es:DBG_DATA+20]         ; CS:IP
    mov bx, [es:DBG_DATA+18]
    jmp short .select
.extra:
    mov al, 3
    mov dx, [es:DBG_DATA]            ; ES:DI
    mov bx, [es:DBG_DATA+4]
.select:
    and byte [es:DBG_MODE], 0FCh
    or [es:DBG_MODE], al
.address:
    mov [es:DBG_SEG], dx
    mov [es:DBG_OFF], bx
.refresh:
    mov di, DBG_CODE+9
    mov si, [es:DBG_OFF]
    mov ds, [es:DBG_SEG]
    mov bp, 10
.row:
    call debug_row
    dec bp
    jnz .row
    push cs
    pop ds
    call debug_driver_draw
    jc .failed
.key:
    call runtime_pump
    call debug_driver_key
    jc .failed
    test al, al
    jz .key
    cmp al, DBG_RESUME               ; F5 also leaves address/confirmation prompts
    je .continue
    cmp byte [es:DBG_EDIT], 0
    jne .edit
    test byte [es:DBG_MODE], DBG_CONFIRM
    jnz .confirm
    cmp al, 18h                      ; F7
    je .step
    cmp al, 17h                      ; F6
    je .code
    cmp al, 19h                      ; F8
    je .memory
    cmp al, 1Dh                      ; F9
    je .stack
    cmp al, 1Eh                      ; F10
    je .extra
    cmp al, 1Bh
    je .ask
    cmp al, 'G'
    je .goto
    cmp al, 'g'
    je .goto
    mov dx, -8
    cmp al, 5
    je .move
    mov dx, 8
    cmp al, 6
    je .move
    mov dx, -1
    cmp al, 7
    je .move
    mov dx, 1
    cmp al, 0Ah
    je .move
    mov dx, -80
    cmp al, 0Eh
    je .move
    mov dx, 80
    cmp al, 0Fh
    jne .key
.move:
    add [es:DBG_OFF], dx
    jmp .refresh
.goto:
    mov ax, [es:DBG_SEG]
    mov [es:DBG_ORIGINAL], ax
    mov ax, [es:DBG_OFF]
    mov [es:DBG_ORIGINAL+2], ax
    mov byte [es:DBG_EDIT], 1
    jmp .refresh
.edit:
    cmp al, 1Bh
    je .cancel
    cmp al, 0Dh
    je .accept
    cmp al, 08h
    je .back
    cmp al, '0'
    jb .key
    cmp al, '9'
    jbe .digit
    and al, 0DFh
    cmp al, 'A'
    jb .key
    cmp al, 'F'
    ja .key
    sub al, 'A'-10-'0'
.digit:
    sub al, '0'
    mov cl, [es:DBG_EDIT]
    cmp cl, 9
    jae .key
    inc byte [es:DBG_EDIT]
    dec cl
    mov di, DBG_SEG
    test cl, 4
    jz .nibble
    mov di, DBG_OFF
.nibble:
    and cl, 3
    xor cl, 3
    shl cl, 1
    shl cl, 1
    xor ah, ah
    shl ax, cl
    mov dx, 0Fh
    shl dx, cl
    not dx
    and [es:di], dx
    or [es:di], ax
    jmp .refresh
.back:
    cmp byte [es:DBG_EDIT], 1
    je .key
    dec byte [es:DBG_EDIT]
    jmp .refresh
.accept:
    mov byte [es:DBG_EDIT], 0
    jmp .refresh
.cancel:
    mov byte [es:DBG_EDIT], 0
    mov dx, [es:DBG_ORIGINAL]
    mov bx, [es:DBG_ORIGINAL+2]
    jmp .address
.ask:
    or byte [es:DBG_MODE], DBG_CONFIRM
    jmp .refresh
.confirm:
    cmp al, 1Bh
    je .stay
    cmp al, 0Dh
    je .chosen
    cmp al, 5                        ; Up selects Cancel, Down selects Restart
    je .safe
    cmp al, 6
    jne .key
    or byte [es:DBG_MODE], DBG_RESTART
    jmp .refresh
.chosen:
    test byte [es:DBG_MODE], DBG_RESTART
    jnz .reset
.stay:
    and byte [es:DBG_MODE], ~DBG_CONFIRM
.safe:
    and byte [es:DBG_MODE], ~DBG_RESTART
    jmp .refresh
.reset:
    call debug_driver_reset
    jmp ROM_SEGMENT:0000h
.step:
    test byte [es:DBG_MODE], DBG_NO_STEP
    jnz .key
    call debug_driver_step
    jc .failed
    mov byte [es:DBG_STEPPING], 1
    jmp short .restore
.continue:
    call debug_driver_resume
    jnc .restore
.failed:
    mov byte [es:DBG_STEPPING], 0
    call debug_driver_abort
.restore:
    cli
    mov bp, [es:DBG_BP]
    mov dx, [es:DBG_SP]
    mov ax, [es:DBG_SS]
    mov ss, ax
    mov sp, dx
    cmp byte [es:DBG_STEPPING], 0
    je .done
    xor ax, ax
    mov ds, ax
    mov ax, [4]
    mov [es:DBG_VECTOR], ax
    mov ax, [6]
    mov [es:DBG_VECTOR+2], ax
    mov word [4], debug_trap
    mov [6], cs
    mov ax, [ss:bp+6]
    and ax, 0200h
    mov [es:DBG_IF], ax
    and word [ss:bp+6], 0FDFFh       ; no intervening maskable IRQ
    or word [ss:bp+6], 0100h
    push cs
    pop ds
.done:
    mov byte [es:DBG_BUSY], 0
    ret

; DS:SI -> ES:DI. Never touch an unpopulated bank or the expansion
; window. Segment addition wraps on the 8088's twenty address lines.
debug_row:
    mov bx, di
    inc di
    mov byte [es:bx], 0
    mov dl, 1
.byte:
    mov ax, si
    mov cl, 4
    shr ax, cl
    mov cx, ds
    add ax, cx
    cmp ax, ROM_SEGMENT
    jae .read
    mov cl, 12
    shr ax, cl
    cmp al, [es:RAM_BLOCKS]
    jae .absent
.read:
    or [es:bx], dl
    mov al, [si]
    jmp short .save
.absent:
    xor al, al
.save:
    inc si
    stosb
    shl dl, 1
    jnz .byte
    ret

; Conservative 8086 whitelist. Do not execute HLT, interrupt/flag or
; segment loads, prefixes, division or port I/O under our TF.
debug_can_step:
    test word [es:DBG_DATA+22], 0100h
    jnz .no
    test byte [es:DBG_CODE], 1
    jz .no
    mov al, [es:DBG_CODE+1]
    cmp al, 40h
    jb .alu
    cmp al, 60h
    jb .yes
    cmp al, 70h
    jb .no
    cmp al, 8Eh
    jb .yes
    cmp al, 8Fh
    jb .no
    cmp al, 9Bh
    jb .yes
    cmp al, 0A0h
    jb .no
    cmp al, 0C0h
    jb .yes
    cmp al, 0C2h
    je .yes
    cmp al, 0C3h
    je .yes
    cmp al, 0C6h
    je .yes
    cmp al, 0C7h
    je .yes
    cmp al, 0CAh
    je .yes
    cmp al, 0CBh
    je .yes
    cmp al, 0D0h
    jb .no
    cmp al, 0D4h
    jb .yes
    cmp al, 0E0h
    jb .no
    cmp al, 0E4h
    jb .yes
    cmp al, 0E8h
    jb .no
    cmp al, 0ECh
    jb .yes
    jmp short .no
.alu:
    and al, 7
    cmp al, 6
    jb .yes
.no:
    or byte [es:DBG_MODE], DBG_NO_STEP
.yes:
    ret
