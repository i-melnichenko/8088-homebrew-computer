; The monitor and LCD share formatting helpers, never a screen buffer.
MENU_FIELD equ 20                     ; fixed width of an Info or status field

; AL=key; return AL=1 only to start disk boot.
menu_key:
    mov ah, [es:MENU_PAGE]
    cmp ah, PAGE_EXIT
    jne .page
    call confirm_key
    jc .main
    jnz boot_idle
    mov byte [es:RESTART_PENDING], 1
    jmp boot_idle
.page:
    cmp ah, PAGE_IMAGES
    jae boot_key
    cmp ah, PAGE_MENU
    je .root
    cmp ah, PAGE_DIAGNOSTICS
    je .diagnostics
    cmp ah, PAGE_CONFIRM
    jne .running
    call confirm_key
    jc .show_diagnostics
    jnz boot_idle
    mov byte [es:RAM_RETURN_PAGE], PAGE_DIAGNOSTICS
    call memory_start
    jmp boot_dirty
.running:
    cmp al, KEY_BACK
    jne boot_idle
    cmp ah, PAGE_IRQ_TEST
    jae .show_diagnostics
    call memory_cancel
    mov al, [es:RAM_RETURN_PAGE]
    jmp boot_page
.diagnostics:
    cmp al, KEY_BACK
    je .main
    mov bx, DIAG_ITEM
    mov cl, DIAG_ITEMS
    cmp al, KEY_ENTER
    jne boot_key.move
    mov al, PAGE_CONFIRM
    cmp byte [es:DIAG_ITEM], 0
    je boot_page
    mov al, PAGE_IRQ_TEST
    jmp boot_page
.main:
    mov al, PAGE_MENU
    jmp boot_page
.show_diagnostics:
    mov al, PAGE_DIAGNOSTICS
    jmp boot_page
.root:
    cmp al, KEY_UP
    jne .down
    cmp byte [es:MENU_SELECTED], 0
    jne .decrement
    mov byte [es:MENU_SELECTED], MENU_ITEMS
.decrement:
    dec byte [es:MENU_SELECTED]
    jmp .changed
.down:
    cmp al, KEY_DOWN
    jne .choose
    inc byte [es:MENU_SELECTED]
    cmp byte [es:MENU_SELECTED], MENU_ITEMS
    jb .changed
    mov byte [es:MENU_SELECTED], 0
    jmp .changed
.choose:
    cmp al, KEY_BACK
    je .exit
    cmp al, KEY_ENTER
    jne .nothing
    mov al, [es:MENU_SELECTED]
    cmp al, MENU_DIAGNOSTICS_INDEX
    jb drive_open
    je .open_diagnostics
    cmp al, MENU_EXIT_INDEX
    jne .nothing                      ; Info is already in the help pane
.exit:
    mov al, PAGE_EXIT
    jmp boot_page
.open_diagnostics:
    mov byte [es:DIAG_ITEM], 0
    jmp .show_diagnostics
.changed:
    mov al, [es:MENU_SELECTED]
    cmp al, SD_DRIVE_C
    ja boot_dirty
    mov [es:SD_DRIVE], al
    jmp boot_dirty
.nothing:
    xor al, al
    ret

; Schedule only the main display. The LCD observes status independently.
menu_render:
    cmp byte [es:MENU_DIRTY], 0
    je .done
    mov byte [es:MENU_DIRTY], 0
    ; Setup opens on drive A. Read the drives before its
    ; first frame and leave the previous screen up until they arrive.
    cmp byte [es:MENU_PAGE], PAGE_MENU
    jne ui_schedule
    cmp byte [es:SD_KNOWN], SD_TRIES
    jae ui_schedule
    cmp byte [es:VIDEO_ACTIVE], 0
    je ui_schedule
    mov byte [es:SD_JOB], JOB_DRIVES
    mov byte [es:MENU_PAGE], PAGE_SD_BUSY
    jmp ui_schedule
.done:
    ret

; Copy a ROM string to one fixed-width field, padded with spaces.
menu_line:
    mov cx, MENU_FIELD
.next:
    lodsb
    test al, al
    jz .pad
    stosb
    loop .next
    ret
.pad:
    mov al, ' '
    rep stosb
    ret

menu_hex16:
    push ax
    mov al, ah
    call menu_hex8
    pop ax
menu_hex8:
    push ax
    mov cl, 4
    shr al, cl
    call menu_nibble
    pop ax
menu_nibble:
    and al, 0Fh
    cmp al, 10
    jb .decimal
    add al, 'A' - 10
    jmp short .write
.decimal:
    add al, '0'
.write:
    stosb
    ret

; DX:AX unsigned value -> seven zero-padded decimal digits (8086 long divide).
menu_decimal7:
    add di, 6
    mov bp, 7
    mov bx, 10
.digit:
    push ax
    mov ax, dx
    xor dx, dx
    div bx
    mov si, ax
    pop ax
    div bx
    add dl, '0'
    mov [es:di], dl
    dec di
    mov dx, si
    dec bp
    jnz .digit
    add di, 8
    ret

menu_hex20:
    push ax
    mov al, dl
    call menu_nibble
    pop ax
    call menu_hex16
    ret

boot_title: db 'BOOT', 0
memory_title: db 'MEMORY TEST', 0
