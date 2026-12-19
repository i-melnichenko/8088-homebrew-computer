; One staged line, no frame allocation. Dirty bits survive rapid key repeats.
; DS=ROM, ES=state. Foreground only, clobbers AX/BX/CX/DX/SI/DI/BP.
UI_FIRST_ROW  equ 3
UI_DIVIDER    equ 19                 ; 19 menu cells, CP437 rule, 20 help cells
UI_HELP_LINES equ 7
UI_HELP_WIDTH equ TFT_COLS - UI_DIVIDER - 3
UI_INFO_ROW   equ UI_FIRST_ROW + MENU_INFO_INDEX * 2
UI_IRQ_ROW    equ UI_FIRST_ROW + 2 * 2
UI_BOTTOM     equ TFT_ROWS - 1
UI_STATUS_ROW equ 7
UI_NOTICE     equ 0FEh
; Match the debugger on Smart IO. Title and shortcuts occupy the first and last rows.
UI_BAR        equ 1Fh
UI_KEY        equ 1Eh
UI_HEADING    equ 30h
UI_RULE       equ 03h
UI_LABEL      equ 0Bh
UI_TEXT       equ 0Fh
UI_ACCENT     equ 0Eh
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

; SI identifies both the UART help text and whether Boot is available.
ui_uart_help:
    mov si, ui_unmounted
    cmp byte [es:API_HOST_MODE], 2
    jne .done
    cmp byte [ss:PC_MOUNTED], 1
    jne .done
    mov si, ui_readonly
    cmp byte [ss:PC_WRITABLE], 1
    jne .done
    mov si, ui_writable
.done:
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
    mov byte [es:UI_RAM_ERROR], 0
    mov byte [es:UI_RAM_PERCENT], 0FFh ; force a fresh snapshot on page entry
    mov byte [es:UI_HELP_ROW], 0
    mov byte [es:UI_HELP_END], UI_FIRST_ROW + UI_HELP_LINES
    mov byte [es:UI_PENDING], 1
.update:
    cmp ah, PAGE_MENU
    jne .boot
    mov al, [es:MENU_SELECTED]
    xor bx, bx
    mov bl, al
    shl bx, 1
    mov si, [ui_root_help+bx]
    jmp short .menu
.boot:
    cmp ah, PAGE_BOOT
    jne .images
    mov al, [es:BOOT_ITEM]
    mov si, ui_sd_hint
    test al, al
    jnz .menu
    ; A host mount can change the hint without moving the selection.
    call ui_uart_help
.menu:
    shl al, 1                        ; blank line between choices
    add al, UI_FIRST_ROW
    cmp al, [es:UI_SELECTION]
    jne .changed
    cmp ah, PAGE_BOOT
    jne .done
    cmp al, UI_FIRST_ROW
    jne .done
.changed:
    or byte [es:UI_ROWS+3], 1 << (UI_BOTTOM - 24) ; Enter depends on the selected action
    test si, si                      ; Info uses live fields instead of a ROM hint
    jz .info
    cmp byte [es:UI_SELECTION], UI_INFO_ROW
    jne .help
    jmp short .bars
.info:
    mov byte [es:UI_HELP_END], UI_FIRST_ROW + INFO_ITEM_COUNT - 1
.bars:
    ; Only entering or leaving Info changes the pane title.
    or byte [es:UI_ROWS], 1 << 1
    jmp short .help
.images:
    cmp ah, PAGE_IMAGES
    jne .progress
    mov al, [es:SD_ITEM]
    add al, UI_FIRST_ROW
    cmp byte [es:UI_SELECTION], 0
    jne .select
    mov si, ui_image_help
.help:
    mov [es:UI_HELP_PTR], si
    mov byte [es:UI_HELP_ROW], UI_FIRST_ROW
.select:
    mov ah, [es:UI_SELECTION]
    mov [es:UI_SELECTION], al
    call ui_mark
    test ah, ah                     ; no previous selection on page entry
    jz .queue
    mov al, ah
    call ui_mark
    jmp short .queue
.progress:
    cmp ah, PAGE_TEST
    je .ram
    cmp ah, PAGE_RESULT
    je .ram
    cmp ah, PAGE_CANCELLED
    jne .done
.ram:
    call ui_ram_schedule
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
    call smart_video_send
    mov al, TFT_UI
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
    ; Always repaint the selection first. Repeated keys replace pending help.
    cmp byte [es:UI_HELP_ROW], 0
    je .idle
    call ui_help_line
    jmp short .paint
.idle:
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
.paint:
    mov dh, [es:UI_ROW]
    call smart_video_position
    mov [es:UI_INK], al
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
    ; ASCII fields and footers use bit 7 to change color. The vertical
    ; rule at the end of a menu row is an actual CP437 glyph.
    test al, 80h
    jz .emit
    cmp byte [es:UI_INK_XOR], 0
    je .emit
    mov al, [es:UI_INK_XOR]
    xor [es:UI_INK], al
    mov al, [es:UI_INK]
    mov ah, TFT_ATTR
    call smart_video_send
    mov ah, TFT_LITERAL
    mov al, [es:UI_LINE + bx]
    cmp bl, UI_DIVIDER
    jne .strip
    cmp al, 0B3h
    je .emit
.strip:
    and al, 7Fh
.emit:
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

; The pane shares one bounded row buffer with the rest of the screen.
; After Info, finish erasing its extra rows even if the selection changes.
ui_help_line:
    mov al, [es:UI_HELP_ROW]
    mov [es:UI_ROW], al
    inc al
    cmp al, [es:UI_HELP_END]
    jb .more
    xor al, al
    cmp word [es:UI_HELP_PTR], 0
    je .more
    mov byte [es:UI_HELP_END], UI_FIRST_ROW + UI_HELP_LINES
.more:
    mov [es:UI_HELP_ROW], al
    mov byte [es:UI_INK_XOR], 0
    mov byte [es:UI_LENGTH], UI_HELP_WIDTH
    mov di, UI_LINE
    mov cx, UI_HELP_WIDTH
    mov si, [es:UI_HELP_PTR]
    test si, si
    jz .info
    mov ah, UI_TEXT
    cmp byte [es:UI_ROW], UI_FIRST_ROW + UI_HELP_LINES
    jae .pad
    lodsb
    mov ah, al
.copy:
    lodsb
    test al, al
    jz .pad
    stosb
    dec cx
    jmp short .copy                  ; lengths checked by UI_HELP at assembly
.pad:
    mov al, ' '
    rep stosb
    mov al, ah
    mov [es:UI_HELP_PTR], si
.ready:
    mov dl, UI_DIVIDER + 2
    ret

; BIOS version is already in the title. Format the other LCD fields in
; the second half of UI_LINE, leaving the first half for the TFT pane.
.info:
    xor bx, bx
    mov bl, [es:UI_ROW]
    sub bl, UI_FIRST_ROW
    shl bx, 1
    mov si, [info_items + 2 + bx]
    mov bp, si
    mov di, UI_LINE + LCD_COLUMNS
    call info_line
    mov si, UI_LINE + LCD_COLUMNS
    mov di, UI_LINE
    mov cx, UI_HELP_WIDTH
.label:
    mov al, [es:si]
    inc si
    cmp al, ':'
    je .gap
    stosb
    loop .label
    mov al, UI_TEXT
    jmp short .ready
.gap:
    mov al, ' '
    rep stosb
    cmp bp, info_banks
    jne .right
    add si, 3                       ; the bank list already expresses the mask
.right:
    ; Drop the colon and right-align the value, keeping embedded colons.
    mov bx, UI_LINE + 2 * LCD_COLUMNS - 1
.trim:
    cmp bx, si
    jbe .label_only
    cmp byte [es:bx], ' '
    jne .value
    dec bx
    jmp short .trim
.value:
    dec di
    mov al, [es:bx]
    mov [es:di], al
    dec bx
    cmp bx, si
    ja .value
    or byte [es:di], 80h
    mov byte [es:UI_INK_XOR], UI_LABEL ^ UI_TEXT
.label_only:
    mov al, UI_LABEL
    jmp short .ready

; AL=row -> DL=column, AL=attribute, UI_LENGTH=cell count (zero skips).
ui_compose:
    mov byte [es:UI_INK_XOR], 0
    mov bx, ax
    mov di, UI_LINE
    mov cx, TFT_COLS
    mov al, ' '
    rep stosb
    mov di, UI_LINE
    cmp bl, 0
    je .title
    cmp bl, UI_BOTTOM
    je .footer
    mov al, [es:UI_PAGE]
    cmp al, UI_NOTICE
    je .notice
    cmp al, PAGE_IRQ_TEST
    je ui_irq
    cmp al, PAGE_IRQ_RESULT
    je ui_irq
    cmp al, PAGE_CONFIRM
    je ui_memory
    cmp al, PAGE_TEST
    je ui_memory
    cmp al, PAGE_RESULT
    je ui_memory
    cmp al, PAGE_CANCELLED
    je ui_memory
    cmp bl, 1
    je .heading
    cmp al, PAGE_MENU
    je .root
    cmp al, PAGE_BOOT
    je .boot
    cmp al, PAGE_IMAGES
    je .images
    ; Boot status and errors share text with the compact renderer.
    sub bl, UI_STATUS_ROW
    cmp bl, 4
    jae .skip
    test bl, bl                      ; header already occupies row 1
    jz .skip
    cmp bl, 3                        ; the TFT has its own Esc hint
    jne .status
    cmp al, PAGE_SD_ERROR
    je .skip
    cmp al, PAGE_NO_BOOT
    je .skip
.status:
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
    mov byte [es:UI_INK_XOR], UI_BAR ^ UI_KEY
    mov al, [es:UI_PAGE]
    mov si, ui_confirm_keys
    cmp al, PAGE_CONFIRM
    je .bar
    mov si, ui_stop_keys
    cmp al, PAGE_TEST
    je .bar
    mov si, ui_lcd_keys
    cmp al, UI_NOTICE
    je .bar
    cmp al, PAGE_SD_BUSY
    je .skip
    cmp al, PAGE_IRQ_TEST
    je .skip
    cmp al, PAGE_MENU
    jne .submenu
    mov si, ui_irq_keys
    cmp byte [es:UI_SELECTION], UI_IRQ_ROW
    je .bar
    mov si, ui_root_keys
    cmp byte [es:UI_SELECTION], UI_INFO_ROW
    jne .bar
    mov si, ui_info_keys
    jmp short .bar
.submenu:
    mov si, ui_boot_keys
    cmp al, PAGE_IMAGES
    jne .source
    cmp byte [es:SD_COUNT], 1
    jne .bar
    mov si, ui_single_image_keys
    jmp short .bar
.source:
    cmp al, PAGE_BOOT
    jne .back
    mov si, ui_keys
    cmp byte [es:BOOT_ITEM], 0
    jne .bar
    call ui_uart_help
    cmp si, ui_unmounted
    mov si, ui_boot_keys
    jne .bar
    mov si, ui_no_disk_keys
    jmp short .bar
.back:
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
    cmp al, PAGE_MENU
    jne .subheading
    mov si, ui_main
    cmp byte [es:UI_SELECTION], UI_INFO_ROW
    jne .heading_text
    mov si, ui_main_info
    jmp short .heading_text
.subheading:
    mov si, ui_boot
    cmp al, PAGE_BOOT
    je .heading_text
    mov si, ui_images
    cmp al, PAGE_IMAGES
    je .heading_text
    mov si, [menu_headers + bx]
    cmp al, PAGE_SD_ERROR
    jne .heading_text
    cmp byte [es:SD_STATUS], 7
    je .heading_text
    mov si, sd_title
.heading_text:
    mov al, UI_HEADING
    jmp .section

; The left column includes the vertical rule. Empty rows only need
; a single glyph. The rest of the TFT was cleared on page entry.
.root:
    sub bl, UI_FIRST_ROW
    cmp bl, MENU_ITEMS * 2
    jae .rule
    test bl, 1
    jnz .rule
    mov si, [menu_names + bx]        ; two rows per two-byte name pointer
    jmp .choice
.boot:
    mov si, boot_uart
    cmp bl, UI_FIRST_ROW
    je .choice
    mov si, boot_sd
    cmp bl, UI_FIRST_ROW + 2
    je .choice
    jmp short .rule
.images:
    sub bl, UI_FIRST_ROW
    cmp bl, [es:SD_COUNT]
    jae .rule
    add di, 2
    call sd_copy_name
    jmp .highlight
.rule:
    mov al, [es:UI_ROW]
    cmp al, 2
    jb .skip
    cmp al, UI_BOTTOM
    jae .skip
    mov dl, UI_DIVIDER
    mov byte [es:UI_LINE], 0B3h
    mov byte [es:UI_LENGTH], 1
    mov al, UI_RULE
    ret
.body:
    mov dl, 1
    mov al, UI_TEXT
    mov byte [es:UI_LENGTH], LCD_COLUMNS
    ret
.choice:
    call menu_line
.highlight:
    mov al, UI_TEXT
    mov bl, [es:UI_ROW]
    cmp bl, [es:UI_SELECTION]
    jne .left
    mov byte [es:UI_LINE], '>'
    mov al, UI_HIGHLIGHT
.left:
    mov byte [es:UI_LINE + UI_DIVIDER], 0B3h
    mov [es:UI_INK_XOR], al
    xor byte [es:UI_INK_XOR], UI_RULE
    xor dl, dl
    mov byte [es:UI_LENGTH], UI_DIVIDER + 1
    ret
.section:
    inc di
.full:
    xor dl, dl
    mov byte [es:UI_LENGTH], TFT_COLS
    mov ah, al
    mov cx, UI_LINE + TFT_COLS
    sub cx, di
.copy:
    lodsb
    test al, al
    jz .end
    cmp al, 1                       ; toggle ink at the next printable cell
    jne .store
    lodsb
    or al, 80h
.store:
    stosb
    loop .copy
.end:
    mov al, ah
    ret

ui_title: db ' HOME 8088'
    times TFT_COLS - ($ - ui_title) - 6 - BIOS_VERSION_LENGTH db ' '
    db 'BIOS ', BIOS_VERSION, 0
ui_main: db 'MAIN MENU         ',0B3h,' ITEM HELP',0
ui_main_info: db 'MAIN MENU         ',0B3h,' SYSTEM INFORMATION',0
ui_boot: db 'BOOT              ',0B3h,' ITEM HELP',0
ui_images: db 'MICROSD IMAGES    ',0B3h,' ITEM HELP',0

; Bound every line and pad shorter hints to erase the previous selection.
%macro UI_HELP 2
    db %1
%%line: db %2,0
    %if $ - %%line > UI_HELP_WIDTH + 1
        %error TFT help line too long
    %endif
%endmacro
%macro UI_HINT 2-8
    UI_HELP %1, %2
    %rotate 2
    %rep %0 - 2
        UI_HELP UI_TEXT, %1
        %rotate 1
    %endrep
    %rep UI_HELP_LINES - (%0 - 1)
        UI_HELP UI_TEXT, ''
    %endrep
%endmacro
ui_root_help: dw ui_boot_hint, ui_memory_hint, ui_irq_hint, 0
ui_boot_hint:
    UI_HELP UI_LABEL, 'UART disk'
    UI_HELP UI_TEXT, 'Boot from your PC'
    UI_HELP UI_TEXT, 'using boardctl.'
    UI_HELP UI_TEXT, ''
    UI_HELP UI_LABEL, 'microSD'
    UI_HELP UI_TEXT, 'Boot from a card'
    UI_HELP UI_TEXT, 'in Smart IO.'
ui_memory_hint:
    UI_HINT UI_ACCENT, 'Erases RAM', '', 'Checks each byte', 'for errors after', 'you confirm.'
ui_irq_hint:
    UI_HINT UI_LABEL, 'Timer IRQ0', '', 'Checks whether the', 'CPU receives all', '8 timer pulses.'
ui_unmounted:
    UI_HINT UI_ACCENT, 'Not mounted', '', 'Mount an image on', 'your PC using', 'boardctl.'
ui_readonly:
    UI_HINT UI_LABEL, 'Read only', '', 'Keep boardctl', 'connected while', 'the OS runs.'
ui_writable:
    UI_HINT UI_LABEL, 'Read / write', '', 'Keep boardctl', 'connected while', 'the OS runs.'
ui_sd_hint:
    UI_HINT UI_LABEL, '1.44 MB images', '', 'Place .IMG files', 'in the root of', 'the FAT card.'
ui_image_help:
    UI_HINT UI_LABEL, 'Boot as drive A', '', 'Writes update the', 'image unless it', 'is read-only.'
ui_notice_text: db 'Menu active on the 20x4 LCD',0
ui_lcd_keys: db '  ',1,'F2',1,'  Return to TFT',0
ui_back_keys: db '  ',1,'Esc',1,'  Back',0
ui_confirm_keys: db '  ',1,'Enter',1,'  Start RAM test    ',1,'Esc',1,'  Cancel',0
ui_stop_keys: db '  ',1,'Esc',1,'  Stop test',0
%macro UI_MENU_KEYS 1
%ifdef UI_AUTO
    db '  ',1,18h,19h,1,' Move     ',1,'Enter',1,' ',%1,'     ',1,'F2',1,' LCD',0
%else
    db '    ',1,18h,19h,1,' Move     ',1,'Enter',1,' ',%1,0
%endif
%endmacro
%macro UI_BOOT_KEYS 1
%ifdef UI_AUTO
    db '  ',1,18h,19h,1,' Move  ',1,'Enter',1,' ',%1,'  ',1,'Esc',1,' Back  ',1,'F2',1,' LCD',0
%else
    db '    ',1,18h,19h,1,' Move     ',1,'Enter',1,' ',%1,'     ',1,'Esc',1,' Back',0
%endif
%endmacro
ui_root_keys: UI_MENU_KEYS 'Open'
ui_irq_keys:  UI_MENU_KEYS 'Test'
ui_keys:      UI_BOOT_KEYS 'Open'
ui_boot_keys: UI_BOOT_KEYS 'Boot'
%ifdef UI_AUTO
ui_info_keys: db '  ',1,18h,19h,1,' Move                    ',1,'F2',1,' LCD',0
ui_no_disk_keys: db '  ',1,18h,19h,1,' Move              ',1,'Esc',1,' Back  ',1,'F2',1,' LCD',0
ui_single_image_keys: db '  ',1,'Enter',1,' Boot           ',1,'Esc',1,' Back  ',1,'F2',1,' LCD',0
%else
ui_info_keys: db '    ',1,18h,19h,1,' Move',0
ui_no_disk_keys: db '    ',1,18h,19h,1,' Move                    ',1,'Esc',1,' Back',0
ui_single_image_keys: db '    ',1,'Enter',1,' Boot                 ',1,'Esc',1,' Back',0
%endif

%include "ui/diagnostics.inc"
