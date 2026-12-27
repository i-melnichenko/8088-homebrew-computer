; QB.COM for the English QuickBASIC 4.5 editor on Smart IO.
BITS 16
CPU 8086
ORG 100h

%define APP_NAME 'QB'
%ifndef QB_HOME
    %define QB_HOME 'B:'
%endif
%define PROGRAM QB_HOME,'\QB.OVL'
%define PAGE_VECTOR 61h
%define RESTORE_CONSOLE restore_dos

; QB.BI declares INTERRUPTX, but the IDE only resolves it at startup.
; Supply the library even if the user opens a program later via File/Open.
; At COM entry DS and ES both address the PSP. Keep an explicit /L or /l
; and leave long command tails intact if the prefix and CR would not fit.
default_library:
    cld
    xor cx, cx
    mov cl, [80h]
    cmp cl, 126 - LIBRARY_LEN
    ja start
    mov si, 81h
    jcxz .insert
.scan:
    lodsb
    cmp al, '/'
    jne .next
    mov al, [si]
    or al, 20h
    cmp al, 'l'
    je start
.next:
    loop .scan
.insert:
    ; SI points at the CR. Move the tail backwards, including the CR.
    mov di, si
    add di, LIBRARY_LEN
    mov cl, [80h]
    inc cx
    std
    rep movsb
    cld
    mov si, library
    mov di, 81h
    mov cx, LIBRARY_LEN
    add [80h], cl
    rep movsb

%include "smart-launch.inc"

library db ' /L ',QB_HOME,'\QB.QLB '
LIBRARY_LEN equ $ - library

; After EXEC the ROM may still be reconnecting. A resumed 80-column
; session retains the old page, so explicitly overwrite it before DOS
; starts printing. Preserve the EXEC status saved on the launcher's stack.
restore_dos:
    mov di, 4
    mov byte [cs:running], 0
.reset:
    mov ax, 3
    int 10h
    jc .retry
    mov byte [cs:painting], 1
    xor dx, dx
    mov bx, 7
    mov ah, 2
    int 10h
    mov ax, 0920h
    mov cx, CELLS
    int 10h
    mov cx, 0607h
    mov ah, 1
    int 10h
    mov byte [cs:painting], 0
    in al, 0C0h
    cmp al, 0D5h
    je .done
.retry:
    dec di
    jz .done
    ; Non-consuming polls advance the ROM handshake. Never hang DOS
    ; if the display was disconnected while the editor was running.
    mov cx, 32
.poll:
    mov ah, 1
    int 16h
    loop .poll
    jmp short .reset
.done:
    ret

; The patched display driver asks for the segment of our aligned text
; page instead of loading B800h. All registers except CX are preserved.
buffer:
    mov cx, cs
    add cx, (page - $$ + 100h) / 16
    iret
old_buffer dd 0

running db 0
output_pending db 0

; QuickBASIC swaps the editor and output pages in RAM, but the runtime and
; DOS write to the BIOS. Mirror their output on the active text page while a
; program runs, so that a missed transfer can be replayed.
video:
    or ah, ah
    jnz .write
    mov byte [cs:dirty], 1
    mov byte [cs:output_pending], 0
    cmp al, 2
    jb .chain
    cmp al, 3
    ja .chain
    cmp byte [cs:running], 0
    je .chain
    push ax
    push bx
    push cx
    push dx
    mov ax, 0600h
    mov bh, 7
    xor cx, cx
    mov dx, (24 << 8) + COLS - 1
    call scroll_page
    mov byte [cs:output_pending], 1
    pop dx
    pop cx
    pop bx
    pop ax
.chain:
    jmp far [cs:old_video]
.write:
    cmp byte [cs:running], 0
    je .chain
    cmp byte [cs:painting], 0
    jne .chain
    push di
    push es
    xor di, di
    mov es, di
    cmp byte [es:0449h], 3
    je .text
    cmp byte [es:0449h], 2
.text:
    pop es
    pop di
    jne .chain
    cmp ah, 6
    je .window
    cmp ah, 7
    je .window
    cmp ah, 8
    je .read
    cmp ah, 9
    je .repeat
    cmp ah, 0Ah
    je .repeat
    cmp ah, 0Eh
    jne .chain
    call teletype
    jmp short .send
.window:
    call scroll_page
.send:
    mov byte [cs:output_pending], 1
    ; D5h stays in the latch after a complete call. Anything else means
    ; that the panel missed it, so request the whole page.
    pushf
    call far [cs:old_video]
    push ax
    in al, 0C0h
    cmp al, 0D5h
    pop ax
    je .sent
    mov byte [cs:dirty], 1
.sent:
    iret
.repeat:
    test bh, bh
    jnz .chain
    call repeat
    jmp short .send
.read:
    ; The editor restores the output page without the BIOS.
    test bh, bh
    jnz .chain
    push dx
    push di
    call cursor_cell
    jc .blank
    mov ax, [cs:di]
.blank:
    pop di
    pop dx
    iret

; DX=cursor from the BDA, CS:DI=its cell. CF=1 outside the page.
cursor_cell:
    push ds
    xor di, di
    mov ds, di
    mov dx, [0450h]
    pop ds
; DX=row:column
text_cell:
    cmp dl, COLS
    cmc
    jc .done
    cmp dh, 25
    cmc
    jc .done
    push ax
    mov al, COLS
    mul dh
    add al, dl
    adc ah, 0
    shl ax, 1
    add ax, page
    mov di, ax
    pop ax
.done:
    ret

; AH=09h or 0Ah, clipped at the end of the page. Preserve all registers.
repeat:
    push ax
    push cx
    push dx
    push di
    push es
    call cursor_cell
    jc .done
    mov dx, previous
    sub dx, di
    shr dx, 1
    cmp cx, dx
    jbe .count
    mov cx, dx
.count:
    jcxz .done
    push cs
    pop es
    cld
    cmp ah, 0Ah
    je .keep
    mov ah, bl
    rep stosw
    jmp short .done
.keep:
    stosb
    inc di
    loop .keep
.done:
    pop es
    pop di
    pop dx
    pop cx
    pop ax
    ret

; AH=0Eh. Output of DOS and of programs started with SHELL. The BIOS moves
; the cursor afterwards. Preserve all registers.
teletype:
    push ax
    push bx
    push cx
    push dx
    push di
    call cursor_cell
    jc .done
    cmp al, 10
    je .feed
    cmp al, 13
    je .done
    cmp al, 8
    je .done
    cmp al, 7
    je .done
    mov [cs:di], al
    inc dl
    cmp dl, COLS
    jb .done
    mov dl, 0
.feed:
    cmp dh, 24
    jne .done
    call text_cell
    mov bh, [cs:di + 1]             ; the new row takes the color at the cursor
    mov ax, 0601h
    xor cx, cx
    mov dl, COLS - 1
    call scroll_page
.done:
    pop di
    pop dx
    pop cx
    pop bx
    pop ax
    ret

serial_handler

%include "quickbasic/smart-screen.inc"

; QuickBASIC's alternate keyboard interface avoids installing PC IRQ
; handlers. 55FEh identifies the driver. 5500h consumes one BIOS key,
; returning AX=scan/ASCII, BX=modifiers, ZF=1 if the queue was empty.
keys:
    cmp ax, 55FEh
    je .identify
    cmp ax, 5500h
    je .poll
    ; The runtime uses ordinary keyboard calls at INPUT and at the
    ; "Press any key" prompt, never the editor's 5500h service. On an XT
    ; with an enhanced keyboard these are AH=10h and 11h.
    test ah, 0EEh                   ; 00h, 01h, 10h or 11h
    jnz .chain
    cmp byte [cs:output_pending], 0
    je .chain
    push ax
    call paint
    pop ax
    cmp byte [cs:dirty], 0
    jne .chain
    mov byte [cs:output_pending], 0
.chain:
    jmp far [cs:old_keys]
.identify:
    ; DX=FFFFh releases the editor keyboard, DX=0 installs it.
    mov [cs:running], dl
    mov byte [cs:output_pending], 0
    ; Allow keyboard polling to settle after loading the editor or
    ; returning from a user program, then send the complete layout.
    mov byte [cs:dirty], 1
    mov byte [cs:retry_polls], 12
    mov byte [cs:idle_polls], 0
    mov byte [cs:last_f10], 0
    mov ax, 4D4Bh
    iret
.poll:
    cmp byte [cs:idle_polls], 0
    je .paint
    dec byte [cs:idle_polls]
    jmp short .peek
.paint:
    call paint
.peek:
    ; The enhanced calls include Ctrl+Insert and Alt with the gray keys.
    mov ah, 11h
    pushf
    call far [cs:old_keys]
    jz .empty
    mov ah, 10h
    pushf
    call far [cs:old_keys]
    call modifiers                  ; before the next events arrive
    ; A successful poll may have started another read. Drain it into
    ; the BIOS queue before QB spends time processing this keystroke.
    push ax
    push bx
    push dx
    call sync_cursor
    pop dx
    pop bx
    pop ax
    mov byte [cs:idle_polls], 0
    ; F10 opens the menu bar like the Alt key. Map it to Alt+F.
    ; QB briefly opens and closes File before settling on the menu bar.
    ; Skip those two intermediate snapshots. A second F10 forces a full
    ; refresh if the panel lost its contents without a link error.
    cmp ax, 4400h
    je .menu
    mov byte [cs:last_f10], 0
    jmp short .normal
.menu:
    cmp byte [cs:last_f10], 0
    je .first
    mov byte [cs:dirty], 1
.first:
    mov byte [cs:last_f10], 1
    mov byte [cs:retry_polls], 2
    mov ax, 2100h
    mov bl, 8
.normal:
    push bp
    mov bp, sp
    and word [bp+6], 0FFBFh
    pop bp
    iret
.empty:
    call modifiers                  ; Alt alone also opens the menu
    push bp
    mov bp, sp
    or word [bp+6], 40h
    pop bp
    iret

; BX=modifiers from 0040:0017, current after the latest keyboard poll.
modifiers:
    push ds
    xor bx, bx
    mov ds, bx
    mov bl, [417h]
    pop ds
    ret

last_f10 db 0
%include "smart-scroll.inc"
%define CUSTOM_PRESENT
%include "smart-text.inc"
