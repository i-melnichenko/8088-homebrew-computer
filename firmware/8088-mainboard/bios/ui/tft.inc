; One staged line, no frame allocation. Dirty bits survive rapid key repeats.
; DS=ROM, ES=state. Foreground only, clobbers AX/BX/CX/DX/SI/DI/BP.
UI_ROOT_ROW   equ 15
UI_BOOT_ROW   equ 9
UI_IMAGE_ROW  equ 6
UI_STATUS_ROW equ 10
UI_NOTICE     equ 0FEh
UI_BAR        equ 1Fh
UI_HEADING    equ 0Bh
UI_TEXT       equ 0Fh
UI_HIGHLIGHT  equ 70h
UI_WARNING    equ 4Fh

; AL=row number. Clobbers BX/CX/DX.
ui_mark:
    xor bx, bx
    mov bl, al
    mov cl, 3
    shr bx, cl
    mov cl, al
    and cl, 7
    mov dl, 1
    shl dl, cl
    or [es:UI_ROWS + bx], dl
    ret

ui_schedule:
    cmp byte [es:SMART_VIDEO], 0
    jne .online
    mov byte [es:UI_PENDING], 0
    ret
.online:
    mov ah, [es:MENU_PAGE]
    cmp byte [es:UI_ACTIVE], 0
    jne .page
    mov ah, UI_NOTICE
.page:
    cmp ah, [es:UI_PAGE]
    je .update
    mov [es:UI_PAGE], ah
    mov byte [es:UI_CLEAR], 1
    mov byte [es:UI_LENGTH], 0
    mov word [es:UI_ROWS], 0FFFFh
    mov word [es:UI_ROWS+2], 3FFFh
    mov byte [es:UI_SELECTION], 0
    mov byte [es:UI_PENDING], 1
.update:
    cmp ah, PAGE_MENU
    jne .boot
    mov al, [es:MENU_SELECTED]
    add al, UI_ROOT_ROW
    jmp short .select
.boot:
    cmp ah, PAGE_BOOT
    jne .images
    mov al, 14                      ; mounted UART disk status
    call ui_mark
    mov al, [es:BOOT_ITEM]
    add al, UI_BOOT_ROW
    jmp short .select
.images:
    cmp ah, PAGE_IMAGES
    jne .progress
    mov al, [es:SD_ITEM]
    add al, UI_IMAGE_ROW
.select:
    mov ah, [es:UI_SELECTION]
    mov [es:UI_SELECTION], al
    call ui_mark
    mov al, ah
    call ui_mark
    jmp short .queue
.progress:
    cmp ah, PAGE_TEST
    jne .done
    or word [es:UI_ROWS], 7 << (UI_STATUS_ROW + 1)
.queue:
    mov byte [es:UI_PENDING], 1
.done:
    ret

; Send at most eight cells per monitor pass, between keyboard responses.
; The ESP32 retains its text cursor during keyboard polls.
ui_step:
    cmp byte [es:UI_PENDING], 0
    je .return
    cmp byte [es:SMART_PHASE], SMART_READY
    jne .return
    cmp byte [es:UI_CLEAR], 0
    je .line
    mov byte [es:UI_CLEAR], 0
    mov ax, (TFT_CONTROL << 8) | TFT_CLEAR
    call smart_video_send
    mov al, TFT_HIDE
    jmp smart_video_send
.return:
    ret
.line:
    cmp byte [es:UI_LENGTH], 0
    jne .burst
    xor bx, bx
    mov ax, [es:UI_ROWS]
    test ax, ax
    jnz .scan
    mov bx, 2
    mov ax, [es:UI_ROWS+2]
    test ax, ax
    jnz .scan
    mov byte [es:UI_PENDING], 0
    ; A drained 60h needs a video word before 60h can be used again.
    mov ax, (TFT_CONTROL << 8) | TFT_HIDE
    jmp smart_video_send
.scan:
    mov dx, ax
    dec ax
    and [es:UI_ROWS+bx], ax
    mov ax, bx
    mov cl, 3
    shl ax, cl
.next:
    shr dx, 1
    jc .row
    inc ax
    jmp short .next
.row:
    mov [es:UI_ROW], al
    call ui_compose
    cmp byte [es:UI_LENGTH], 0
    je .line
    mov dh, [es:UI_ROW]
    call smart_video_position
    mov ah, TFT_ATTR
    call smart_video_send
    mov byte [es:UI_OFFSET], 0
.burst:
    xor bx, bx
    mov bl, [es:UI_OFFSET]
    mov cx, 8
    mov ah, TFT_LITERAL
.cell:
    mov al, [es:UI_LINE + bx]
    call smart_video_send
    inc bl
    cmp bl, [es:UI_LENGTH]
    je .sent
    loop .cell
    mov [es:UI_OFFSET], bl
    ret
.sent:
    mov byte [es:UI_LENGTH], 0
    ret

; AL=row -> DL=column, AL=attribute, UI_LENGTH=cell count (zero skips).
ui_compose:
    mov bx, ax
    mov di, UI_LINE
    mov cx, TFT_COLS
    mov al, ' '
    rep stosb
    mov di, UI_LINE
    cmp bl, 1
    je .title
    cmp bl, 28
    je .footer
    mov al, [es:UI_PAGE]
    cmp al, UI_NOTICE
    je .notice
    cmp bl, 4
    je .heading
    cmp al, PAGE_MENU
    je .root
    cmp al, PAGE_BOOT
    je .boot
    cmp al, PAGE_IMAGES
    je .images
    cmp al, PAGE_INFO
    je .info
    cmp al, PAGE_CONFIRM
    je .confirm
    ; Shared diagnostic, error and progress text from the compact renderer.
    sub bl, UI_STATUS_ROW
    cmp bl, 4
    jae .skip
    test bl, bl                      ; header already occupies row 4
    jz .skip
    mov al, LCD_COLUMNS
    mul bl
    mov si, SCREEN_BUFFER
    add si, ax
    mov cx, LCD_COLUMNS
    push ds
    push es
    pop ds
    rep movsb
    pop ds
    jmp .body
.skip:
    ret
.title:
    mov si, ui_title
    jmp .bar
.footer:
    mov al, [es:UI_PAGE]
    mov si, ui_confirm_keys
    cmp al, PAGE_CONFIRM
    je .bar
    mov si, ui_lcd_keys
    cmp al, UI_NOTICE
    je .bar
    cmp al, PAGE_SD_BUSY
    je .skip
    cmp al, PAGE_IRQ_TEST
    je .skip
    mov si, ui_keys
    cmp al, PAGE_MENU
    je .bar
    cmp al, PAGE_BOOT
    je .bar
    cmp al, PAGE_IMAGES
    je .bar
    mov si, ui_back_keys
.bar:
    mov al, UI_BAR
    jmp .full
.notice:
    cmp bl, 13
    jne .skip
    mov si, ui_notice_text
    jmp .heading_text
.heading:
    xor bx, bx
    mov bl, al
    shl bx, 1
    mov si, [menu_headers + bx]
    cmp al, PAGE_SD_ERROR
    jne .main
    cmp byte [es:SD_STATUS], 7
    je .heading_text
    mov si, sd_title
    jmp short .heading_text
.main:
    cmp al, PAGE_MENU
    jne .heading_text
    mov si, ui_system
.heading_text:
    mov al, UI_HEADING
    jmp .wide
.root:
    cmp bl, 13
    jne .root_items
    mov si, ui_main
    jmp short .heading_text
.root_items:
    cmp bl, UI_ROOT_ROW
    jb .summary
    sub bl, UI_ROOT_ROW
    cmp bl, MENU_ITEMS
    jae .skip
    shl bx, 1
    mov si, [menu_names + bx]
    jmp .choice
.summary:
    sub bl, 6
    cmp bl, 6
    jae .skip
    shl bx, 1
    mov si, [ui_summary + bx]
    jmp .field
.boot:
    cmp bl, 14
    je .mount
    mov si, boot_uart
    cmp bl, UI_BOOT_ROW
    je .choice
    mov si, boot_sd
    cmp bl, UI_BOOT_ROW + 1
    je .choice
    ret
.mount:
    mov si, ui_unmounted
    cmp byte [es:API_HOST_MODE], 2
    jne .mount_text
    cmp byte [ss:PC_MOUNTED], 1
    jne .mount_text
    mov si, ui_readonly
    cmp byte [ss:PC_WRITABLE], 1
    jne .mount_text
    mov si, ui_writable
.mount_text:
    mov al, UI_TEXT
    jmp .wide
.images:
    sub bl, UI_IMAGE_ROW
    cmp bl, [es:SD_COUNT]
    jae .skip
    add di, 2
    call sd_copy_name
    jmp short .highlight
.info:
    sub bl, 6
    cmp bl, INFO_ITEM_COUNT
    jae .skip
    shl bx, 1
    mov si, [info_items + bx]
.field:
    call info_line
.body:
    mov dl, 10
    mov al, UI_TEXT
    mov byte [es:UI_LENGTH], LCD_COLUMNS
    ret
.confirm:
    cmp bl, 11
    jne .skip
    mov si, memory_confirm_warning
    mov al, UI_WARNING
    jmp short .wide
.choice:
    call menu_line
.highlight:
    mov al, UI_TEXT
    mov bl, [es:UI_ROW]
    cmp bl, [es:UI_SELECTION]
    jne .normal
    mov byte [es:UI_LINE], '>'
    mov al, UI_HIGHLIGHT
.normal:
    mov dl, 6
    mov byte [es:UI_LENGTH], 28
    ret
.wide:
    mov dl, 4
    mov byte [es:UI_LENGTH], 32
    jmp short .string
.full:
    xor dl, dl
    mov byte [es:UI_LENGTH], TFT_COLS
.string:
    mov ah, al
    xor cx, cx
    mov cl, [es:UI_LENGTH]
.copy:
    lodsb
    test al, al
    jz .end
    stosb
    loop .copy
.end:
    mov al, ah
    ret

ui_title: db '  HOME 8088     |     BIOS ', BIOS_VERSION, 0
ui_system: db 'SYSTEM INFORMATION',0
ui_main: db 'MAIN MENU',0
ui_summary: dw info_cpu, info_ram, info_pic_missing, info_pit_missing, info_timer_software, info_uart_polling
ui_unmounted: db 'UART disk     Not mounted',0
ui_readonly: db 'UART disk     Read only',0
ui_writable: db 'UART disk     Read / write',0
ui_notice_text: db 'Menu active on the 20x4 LCD',0
ui_lcd_keys: db '  F2  Return to TFT',0
ui_back_keys: db '  Esc  Back',0
ui_confirm_keys: db '  Enter  Start RAM test    Esc  Cancel',0
%ifdef UI_AUTO
ui_keys: db '  ',18h,19h,' Move  Enter Open  Esc Back  F2 LCD',0
%else
ui_keys: db '    ',18h,19h,' Move     Enter Open     Esc Back',0
%endif
