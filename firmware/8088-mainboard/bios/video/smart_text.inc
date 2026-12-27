; Foreground only, ES=BIOS state. A video word consists of an operation
; with the high nibble, followed by 9x with the low nibble. Acks alternate
; 7Fh (never a key) and D5h (also the F5h start ack).
TFT_TEXT    equ 80h
TFT_ATTR    equ 0A0h
TFT_LITERAL equ 0C0h
TFT_RECT    equ 10h                 ; start of a rectangle packet, 10h..13h
TFT_COMMIT  equ 0EFh
TFT_ACCEPTED equ 0A5h
TFT_REJECTED equ 5Ah
TFT_40      equ 46h                 ; clear and select 40x25
TFT_HIDE    equ 47h
TFT_FILL    equ 4Bh                 ; fill text cells with spaces in the current attribute
TFT_CGA     equ 4Ch                 ; 320x200, 4 colors
TFT_INDEXED equ 4Eh                 ; 320x200, 256 colors
TFT_80      equ 54h                 ; clear and select 80x25
TFT_RESUME  equ 55h                 ; 55h/56h retain matching text pages
TFT_HOLD    equ 57h                 ; defer text snapshots until TFT_PRESENT
TFT_PRESENT equ 58h
TFT_CORNER  equ 5Ah                 ; mark the cursor as the top left corner of a window
TFT_X40     equ 80h                 ; extended columns 40..79
TFT_SCROLL  equ 0C0h                ; scroll from the corner to the cursor, plus rows, 0=clear
TFT_DOWN    equ 20h                 ; scroll down instead

; Start a fresh F5 session even if a keyboard reply is outstanding.
; CF=timeout. Clobbers AX/CX/DX.
video_text_start:
    mov ax, 4BF0h
    call smart_exchange
    jc .done
    mov ax, 0D5F5h
    jmp smart_exchange
.done:
    ret

video_menu_begin:
%ifndef RAM_FLASHER
    cmp al, UI_TERMINAL
    jne .menu
    mov al, TFT_40
    call tft_control
    mov al, TFT_HIDE
    jmp tft_control
.menu:
%endif
    cmp al, UI_UPDATE
    mov al, TFT_HOLD
    je tft_control
    call tft_control
    mov al, TFT_40
    call tft_control
    mov al, TFT_HIDE
    call tft_control
    mov al, UI_TEXT
    call video_attr
    mov al, TFT_FILL
    jmp tft_control

; A drained 60h needs a video word before 60h can be used again.
video_menu_end:
    mov al, TFT_PRESENT
    jmp tft_control

tft_control:
    mov ah, SMART_CONTROL
    jmp smart_send_word

video_attr:
    mov ah, TFT_ATTR
    jmp smart_send_word
video_literal:
    mov ah, TFT_LITERAL
    jmp smart_send_word

; DH=row DL=column. All registers preserved.
video_position:
    push ax
    mov ah, SMART_CONTROL
    mov al, dl
    cmp al, 40
    jb .column
    add al, TFT_X40 - 40
.column:
    call smart_send_word
    mov al, dh
    add al, VIDEO_COLS
    call smart_send_word
    pop ax
    ret
