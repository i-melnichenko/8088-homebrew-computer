; The ROM loop and INT 16h poll UART and Smart IO cooperatively.
; The BDA ring at 0040:001E..003D holds up to fifteen AX keys.
KEYBOARD_BEGIN equ 001Eh
KEYBOARD_END equ 003Eh
WARM_BOOT_KEY equ 53FFh               ; reserved Smart IO / framed UART event

; Only input devices can request a restart. INT 16h/AH=05h just stores AX.
keyboard_event:
    cmp ax, WARM_BOOT_KEY
    jne keyboard_enqueue
    cmp byte [es:OS_RUNNING], 1
    jne .ignore
    mov byte [es:WARM_PENDING], 1
.ignore:
    clc
    ret

; AX=ASCII:scan (AL=ASCII, AH=scan). CF=1 if the ring is full.
keyboard_enqueue:
    push es
    LOAD_BDA dx
    add dx, 0040h
    mov es, dx
    mov bx, [es:001Ch]
    mov dx, bx
    add dx, 2
    cmp dx, KEYBOARD_END
    jb .next
    mov dx, KEYBOARD_BEGIN
.next:
    cmp dx, [es:001Ah]
    je .full
    mov [es:bx], ax
    mov [es:001Ch], dx
    pop es
    clc
    ret
.full:
    pop es
    stc
    ret

; AX=oldest key, CF=1 if empty. Peek never advances the BDA head.
keyboard_peek:
    push es
    LOAD_BDA ax
    add ax, 0040h
    mov es, ax
    mov bx, [es:001Ah]
    cmp bx, [es:001Ch]
    je .empty
    mov ax, [es:bx]
    pop es
    clc
    ret
.empty:
    pop es
    stc
    ret

keyboard_take:
    call keyboard_peek
    jc .done
    push es
    LOAD_BDA dx
    add dx, 0040h
    mov es, dx
    mov word [es:bx], 0              ; don't retain consumed password keystrokes
    add bx, 2
    cmp bx, KEYBOARD_END
    jb .head
    mov bx, KEYBOARD_BEGIN
.head:
    mov [es:001Ah], bx
    pop es
    clc
.done:
    ret

; Menu and payloads consume the same queue. Never read raw UART here;
; incoming host events have already been checked by the frame decoder.
keyboard_menu_step:
    cmp byte [es:OS_RUNNING], 0
    jne .nothing
    cmp byte [es:MENU_PAGE], PAGE_SD_BUSY
    jne .take
    cmp byte [es:SD_JOB], JOB_DRIVES ; the menu is about to appear, keep its keys
    je .nothing
.take:
    call keyboard_take
    jc .nothing
    mov bl, [es:MENU_PAGE]
    cmp bl, PAGE_POST
    jne .normal
    cmp byte [es:VIDEO_ACTIVE], 0
    je .headless
    cmp ax, 3C00h                   ; F2, PC extended key via Smart IO or UART
    je .setup
    cmp ah, 53h                     ; Del, gray or on the keypad
    je .setup
    cmp byte [es:POST_PASSED], 1
    jne .nothing
    jmp boot_disk
.setup:
    mov al, PAGE_MENU
    jmp boot_page
.headless:
    ; Enter on a keyboard-only module can still start the saved disk.
    cmp al, 0Dh
    jne .menu
    cmp byte [es:RAM_SKIPPED], 0
    je boot_disk
    jmp .nothing
.menu:
    ; Preserve normal UART/keyboard navigation without a local display.
    mov byte [es:MENU_PAGE], PAGE_MENU
    mov byte [es:MENU_DIRTY], 1
.normal:
    cmp al, 0Dh
    je .enter
    cmp al, 1Bh
    je .back
    cmp al, 0E0h                    ; gray arrows
    je .arrow
    test al, al
    jnz .nothing
.arrow:
    cmp ah, 48h
    je .up
    cmp ah, 50h
    jne .nothing
    mov al, KEY_DOWN
    jmp menu_key
.up:
    mov al, KEY_UP
    jmp menu_key
.enter:
    mov al, KEY_ENTER
    jmp menu_key
.back:
    mov al, KEY_BACK
    jmp menu_key
.nothing:
    xor al, al
    ret
