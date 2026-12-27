; NC.COM for Microsoft MS-DOS 3.31. Let NC use its virtual text page in
; conventional RAM and present changes through the Smart IO text BIOS.
BITS 16
CPU 8086
ORG 100h

%define APP_NAME 'NC'
%define PROGRAM '?:\NC.EXE'

; DOS 3.31 puts the full path of NC.COM after the environment's double
; NUL and a word count. Use its drive even when PATH found us from B:.
launcher_drive:
    cld
    mov ax, [2Ch]                    ; PSP environment segment
    or ax, ax
    jz failed
    mov es, ax
    xor di, di
    xor ax, ax
    mov cx, 8000h                    ; bound the search to 32 KiB
.next:
    repne scasb
    jne failed
    cmp byte [es:di], 0
    jne .next
    mov ax, [es:di+3]                ; skip the second NUL and count
    cmp ah, ':'
    jne failed
    mov [program], al
    mov [load_name], al
    push cs                          ; DOS resize needs ES = PSP
    pop es

%include "smart-launch.inc"

; NC 2.00 asks for a virtual page (FEh), then notifies the driver of
; writes (FFh). Defer display I/O until NC is ready for keyboard input.
video:
    cmp ah, 0FEh
    je .page
    cmp ah, 0FFh
    je .dirty
    cmp ah, 6
    je scroll
    cmp ah, 7
    je scroll
    jmp far [cs:old_video]
.page:
    mov di, cs
    add di, (page - $$ + 100h) / 16
    mov es, di
    xor di, di
    iret
.dirty:
    mov byte [cs:dirty], 1
    iret

; NC mixes virtual-page writes with BIOS window clears and scrolling.
scroll:
    call scroll_page
    jmp short video.dirty

serial_handler

keys:
    cmp byte [cs:dirty], 0
    je .chain
    mov byte [cs:dirty], 0
    mov byte [cs:painting], 1
    call present
    mov byte [cs:painting], 0
.chain:
    jmp far [cs:old_keys]

%include "smart-scroll.inc"
%include "smart-text.inc"
