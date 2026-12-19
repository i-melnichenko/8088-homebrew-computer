BITS 16
CPU 8086
ORG 100h
%include "port.inc"

%ifndef PORT
%define PORT 0xC0
%endif
%if PORT != 0xA0 && PORT != 0xC0
%error "Unsupported window"
%endif

    cld
    push cs
    pop ds
    mov [entry_sp], sp
    smart_owner 1
    mov si, title
    call puts
sync:
    ; Finish long terminal writes before starting the ESP's one-second lease.
    mov byte [in_notice], 0
    mov byte [state], 0FFh
    mov byte [action], 0
    mov byte [good], 0
    ; A stale U8 cannot answer both challenges.
    mov dl, 0FFh
    mov ax, 4BF0h
    call request
    mov ax, 0C5F3h             ; request pairing UI, not the legacy text-only mode
    call request
    mov dl, 80h
    mov bx, 0060h
.next:
    mov ax, bx
    or al, [action]
    mov byte [action], 0
    call request
    xor bx, 8001h              ; alternate sequence even on control requests
    cmp byte [good], 16
    jae .received
    inc byte [good]
.received:
    and al, 7Fh
    cmp al, 4
    je .notice
    cmp byte [in_notice], 0
    jne .message
    cmp al, 1
    je .offline
    cmp al, 3
    je .format
    cmp al, 27
    jne .data
    cmp byte [state], 0
    je exit
    mov si, unexpected_esc
    jmp stopped
.data:
    mov ah, al
    cmp byte [state], 0
    je .ready
    mov byte [state], 0
    mov byte [warned], 0
    mov si, ready
    call puts
.ready:
    mov al, ah
    or al, al
    jz .next
    mov si, lost
    cmp al, 2
    je .print
    mov si, newline
    cmp al, 13
    je .print
    mov si, erase
    cmp al, 8
    je .print
    call putc
    jmp .next
.offline:
    mov si, disconnected
    jmp .status
.format:
    mov si, unsupported
.status:
    cmp al, [state]
    je .next
    mov [state], al
.print:
    call puts
    jmp .next
.notice:
    mov byte [in_notice], 1
    mov si, line_start
    jmp .print
.message:
    cmp al, 13
    je .end
    call putc
    jmp .next
.end:
    mov byte [in_notice], 0
    mov si, newline
    jmp .print

; AL command, AH expected bits, DL mask. One OUT per request. Poll the
; same latch until the expected sequence arrives. Service boardctl throughout.
request:
    mov [sent], al
    out PORT, al
    mov di, 32
.retry:
    push ax
    mov ah, 01h
    int 16h
    jz .wait
    xor ah, ah
    int 16h
    cmp al, 27
    je exit
    ; Only control keys from the terminal can change the link. Printable
    ; input cannot disconnect a keyboard or start a new discovery.
    cmp al, 4                 ; Ctrl+D
    je .disconnect
    cmp byte [state], 1       ; search and selection only while offline
    je .offline
    cmp byte [state], 0
    jne .wait
    cmp al, 32
    jb .wait
    cmp byte [warned], 0
    jne .wait
    mov byte [warned], 1
    mov si, from_terminal
    call puts
    jmp .wait
.offline:
    cmp al, 9                 ; Tab
    je .scan
    cmp al, '1'
    jb .wait
    cmp al, '9'
    ja .wait
    sub al, '1'
    shl al, 1
    add al, 6
    mov [action], al
    jmp .wait
.scan:
    mov byte [action], 2
    jmp .wait
.disconnect:
    mov byte [action], 4
.wait:
    pop ax
    mov cx, 1024
.delay:
    loop .delay
    in al, PORT
    mov dh, al
    and dh, dl
    cmp dh, ah
    jne .again
    in al, PORT
    mov dh, al
    and dh, dl
    cmp dh, ah
    jne .again
    ret
.again:
    dec di
    jnz .retry
    ; HOME8088 clears the terminal at INT 20h. Keep the failed exchange
    ; visible and release capture before doing any slow terminal output.
    mov sp, [entry_sp]
    mov [received], al
    mov al, 0F2h
    out PORT, al
    mov si, timeout
    call puts
    mov al, [sent]
    call hex
    mov si, last_in
    call puts
    mov al, [received]
    call hex
    ; Restart only a running poll session. Never replay a selection or
    ; concatenate a partial passkey with messages from a new session.
    cmp byte [sent], 60h
    jb .stop
    cmp byte [sent], 61h
    ja .stop
    cmp byte [in_notice], 0
    jne .stop
    cmp byte [good], 16
    jae .recover
    cmp byte [retried], 0
    jne .stop
.recover:
    mov byte [retried], 1
    mov si, recovering
    call puts
    jmp sync
.stop:
    mov si, newline
stopped:
    call puts
    mov al, 0F2h
    out PORT, al
    mov si, prompt
    call puts
.wait:
    xor ah, ah
    int 16h
    cmp al, 27
    je exit
    or al, 20h
    cmp al, 'r'
    jne .wait
    mov sp, [entry_sp]
    mov byte [retried], 0
    mov si, recovering
    call puts
    jmp sync
exit:
    mov al, 0F2h               ; disable capture and discard queued input
    out PORT, al
    smart_owner 0
    mov si, newline
    call puts
    int 20h

hex:
    push ax
    mov cl, 4
    shr al, cl
    call .digit
    pop ax
    and al, 0Fh
.digit:
    add al, '0'
    cmp al, '9'
    jbe putc
    add al, 7
    jmp putc

puts:
    push ax
.next:
    lodsb
    or al, al
    jz .done
    call putc
    jmp .next
.done:
    pop ax
    ret

putc:
    push bx
    push si
    xor bx, bx
    mov ah, 0Eh
    int 10h
    pop si
    pop bx
    ret

entry_sp dw 0
sent db 0
received db 0
retried db 0
good db 0
warned db 0
state db 1
action db 0
in_notice db 0
title db 'Smart IO BLE keyboard v2.3',13,10
      db 'Terminal: Tab scan, 1-9 connect, Ctrl+D disconnect, Esc exit',13,10,0
line_start db 13,10,'> ',0
disconnected db 'Waiting. Tab to scan.',13,10,0
unsupported db 13,10,'Unsupported keyboard report',13,10,0
ready db 13,10,'Connected. Type here.',13,10,0
from_terminal db 13,10,'Input came via Mac. Type on the BLE keyboard.',13,10,0
lost db 13,10,'[queue full]',13,10,0
timeout db 13,10,'No keyboard reply. OUT=',0
last_in db ' IN=',0
unexpected_esc db 13,10,'Unexpected BLE Esc while offline.',13,10,0
recovering db 13,10,'Restarting link...',13,10,0
prompt db 'Link stopped. R retry, Esc exit.',13,10,0
newline db 13,10,0
erase db 8,' ',8,0
