; One staged line, no frame allocation. Dirty bits survive rapid key repeats.
; DS=ROM, ES=state. Foreground only, clobbers AX/BX/CX/DX/SI/DI/BP.
UI_FIRST_ROW  equ 2                  ; row 1 stays blank below the title
UI_ITEM_ROWS  equ 2                  ; one blank row between items
UI_DIVIDER    equ 19                 ; 19 menu cells, CP437 rule, 20 pane cells
UI_PANE       equ UI_DIVIDER + 2
UI_PANE_WIDTH equ VIDEO_COLS - 1 - UI_PANE
UI_HINT_ROWS  equ 8
%include "ui/rows.inc"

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

; AL=page -> SI=descriptor. Clobbers AH.
ui_page:
    xor ah, ah
    mov si, ax
    shl si, 1
    shl si, 1
    shl si, 1
    add si, ui_pages
    ret

; DI=menu, AL=index -> BX=item. Clobbers AX.
ui_item:
    mov ah, UI_ITEM_SIZE
    mul ah
    mov bx, ax
    lea bx, [bx+di+UI_MENU_ITEMS]
    ret

ui_schedule:
    cmp byte [es:VIDEO_ACTIVE], 0
    jne .online
    mov byte [es:UI_PENDING], 0
    ret
.online:
    mov al, [es:MENU_PAGE]
    cmp al, [es:UI_PAGE]
    je .update
    mov [es:UI_PAGE], al
    mov byte [es:UI_BEGIN], UI_NEW
    cmp al, PAGE_POST
    jne .setup
    mov byte [es:UI_BEGIN], UI_TERMINAL
.setup:
    mov byte [es:UI_LENGTH], 0
    mov word [es:UI_ROWS], 0FFFFh
    mov word [es:UI_ROWS+2], (1 << (VIDEO_ROWS - 16)) - 1
    mov byte [es:UI_SELECTION], 0
    mov byte [es:UI_RAM_ERROR], 0
    mov byte [es:UI_RAM_PERCENT], 0FFh ; force a fresh snapshot on page entry
    mov byte [es:UI_HELP_ROW], 0
    mov byte [es:UI_HELP_END], UI_FIRST_ROW + UI_HINT_ROWS
    mov byte [es:UI_PENDING], 1
.update:
    call ui_page
    mov di, [si+UI_PAGE_MENU]
    test di, di
    jnz .menu
    cmp al, PAGE_POST
    je .done
    cmp al, PAGE_CANCELLED
    jbe .ram
    cmp al, PAGE_IMAGES
    jne .done
    mov al, [es:SD_ITEM]
    add al, UI_FIRST_ROW
    cmp al, [es:UI_SELECTION]
    je .done
    jmp short .select
.ram:
    call ui_ram_schedule
    jmp short .queue
.menu:
    mov bx, [di]
    mov cl, [es:bx]
    mov al, cl
    call ui_item
    mov si, [bx+UI_ITEM_PANE]
    cmp byte [es:UI_PAGE], PAGE_SD_ERROR
    jne .row
    mov si, UI_PANE_ERROR            ; replaces the help until the next key
.row:
    mov al, cl
    shl al, 1
    add al, UI_FIRST_ROW
    cmp al, [es:UI_SELECTION]
    je .done
    mov [es:UI_HELP_PTR], si
    mov byte [es:UI_HELP_ROW], UI_FIRST_ROW
    cmp si, UI_PANES
    jae .action
    mov cx, [ui_pane_ends+si]
    cmp cl, [es:UI_HELP_END]
    jbe .action
    mov [es:UI_HELP_END], cl
.action:
    or byte [es:UI_ROWS+3], 1 << (UI_BOTTOM - 24) ; Enter depends on the selected item
.select:
    mov ah, [es:UI_SELECTION]
    mov [es:UI_SELECTION], al
    call ui_mark
    test ah, ah                      ; no previous selection on page entry
    jz .queue
    mov al, ah
    call ui_mark
.queue:
    ; A new incremental update also needs a frame boundary. Keep an
    ; in-flight update open across repeated keys and progress samples.
    cmp byte [es:UI_PENDING], 0
    jne .done
    mov byte [es:UI_BEGIN], UI_UPDATE
    mov byte [es:UI_PENDING], 1
.done:
    ret

; Send at most eight cells per monitor pass. The driver owns the cursor
; between slices and arbitrates access to the display with other devices.
ui_step:
    cmp byte [es:UI_PENDING], 0
    je .return
    call video_menu_ready
    jnz .return
.ready:
    mov al, [es:UI_BEGIN]
    test al, al
    je .line
    ; Short mailbox operations keep the last complete screen on the TFT.
    ; Wait for video_menu_ready first so F6 cannot overwrite a key reply.
    cmp byte [es:UI_PAGE], PAGE_SD_BUSY
    jne .begin
    mov byte [es:UI_PENDING], 0
    ret
.begin:
    mov byte [es:UI_BEGIN], 0
    jmp video_menu_begin
.return:
    ret
.line:
    cmp byte [es:UI_LENGTH], 0
    jne ui_burst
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
    call ui_pane_line
    jmp ui_paint
.idle:
    mov byte [es:UI_PENDING], 0
    jmp video_menu_end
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
    jmp ui_paint

; UI_ROW=row -> DL=column, AL=attribute, UI_LENGTH=cell count (zero skips).
; Row handlers get AL=page, BL=row, SI=descriptor and DI=UI_LINE (blank).
ui_compose:
    call ui_blank
    mov al, [es:UI_PAGE]
    cmp al, PAGE_POST
    je ui_post
    call ui_page
    test bl, bl
    jz ui_title
    cmp bl, UI_BOTTOM
    je ui_footer
    mov si, [si+UI_PAGE_MENU]
    test si, si
    jnz ui_menu_row
    cmp al, PAGE_IMAGES
    je ui_list
    cmp al, PAGE_CANCELLED
    ja ui_irq
    jmp ui_memory

; Row 0 says where the user is. Only a changing state goes on the right.
; A title that asks a question announces a destructive action in red.
ui_title:
    mov si, [si]
    inc di
    call ui_copy
    mov ah, UI_BAR
    cmp byte [es:di-1], '?'
    jne .drive
    mov ah, UI_ALERT
.drive:
    mov al, [es:UI_PAGE]
    cmp al, PAGE_DRIVE
    je .letter
    cmp al, PAGE_IMAGES
    jne .state
.letter:
    mov al, [es:SD_DRIVE]
    add [es:UI_LINE+7], al           ; DRIVE A, B or C
    jmp short .bar
.state:
    mov si, ui_badge_error
    cmp al, PAGE_SD_ERROR
    je .badge
    mov si, ui_badge_running
    cmp al, PAGE_TEST
    je .badge
    cmp al, PAGE_IRQ_TEST
    je .badge
    mov si, ui_badge_stopped
    cmp al, PAGE_CANCELLED
    je .badge
    cmp al, PAGE_RESULT
    je .memory
    cmp al, PAGE_IRQ_RESULT
    jne .bar
    mov si, ui_badge_pass
    mov al, [es:IRQ_TEST_RESULT]
    test al, al
    jz .badge
    mov si, ui_badge_timeout
    cmp al, 1
    je .badge
    mov si, ui_badge_skipped
.badge:
    jmp ui_badge
.bar:
    mov al, ah
    jmp ui_wide
.memory:
    mov si, ui_badge_pass
    cmp byte [es:UI_RAM_ERROR], 0
    je .badge
    mov si, ui_badge_fail
    jmp short .badge

; Row 24 mirrors the title: what Enter does on the left, where Esc leads
; on the right. A key without an action has no hint.
ui_footer:
    mov byte [es:UI_INK_XOR], UI_BAR ^ UI_KEY
    mov di, [si+UI_PAGE_MENU]
    push si
    mov si, [si+UI_PAGE_ENTER]
    test di, di
    jz .enter
    mov bx, [di]
    mov al, [es:bx]
    call ui_item
    mov si, [bx+UI_ITEM_VERB]
.enter:
    test si, si
    jz .escape
    push si
    mov di, UI_LINE
    mov si, .enter_key
    call ui_copy
    pop si
    call ui_copy
.escape:
    pop si
    mov si, [si+UI_PAGE_ESC]
    test si, si
    jz .done
    mov di, UI_LINE + VIDEO_COLS - 1
    call ui_right
    sub di, 5
    mov si, .escape_key
    call ui_copy
.done:
    mov al, UI_BAR
    jmp ui_wide
.enter_key: db UI_TOGGLE,'Enter',UI_TOGGLE,0
.escape_key: db UI_TOGGLE,'Esc',UI_TOGGLE,0

; SI=menu. The left column includes the vertical rule. Rows between the
; items need a single glyph, the module filled the page on entry.
ui_menu_row:
    mov al, bl
    sub al, UI_FIRST_ROW
    jb .rule
    shr al, 1
    jc .rule
    cmp al, [si+UI_MENU_COUNT]
    jae .rule
    mov di, si
    call ui_item
    mov si, [bx]
    mov di, UI_LINE + 3
    call ui_copy
    mov byte [es:UI_LINE + UI_DIVIDER], UI_VRULE
    mov byte [es:UI_LENGTH], UI_DIVIDER + 1
    xor dl, dl
; Mark UI_LINE if this row is selected -> AL=attribute. Clobbers BL.
ui_choice:
    mov al, UI_TEXT
    mov bl, [es:UI_ROW]
    cmp bl, [es:UI_SELECTION]
    jne .done
    mov byte [es:UI_LINE + 1], UI_POINTER
    mov byte [es:UI_INK_XOR], 0      ; tags take the color of the selection
    mov al, UI_SELECT
.done:
    ret
ui_menu_row.rule:
    mov byte [es:di], UI_VRULE
    mov byte [es:UI_LENGTH], 1
    mov dl, UI_DIVIDER
    mov al, UI_RULE
    ret

; The pane shares one bounded row buffer with the rest of the screen.
; After Info, finish erasing its extra rows even if the selection changes.
ui_pane_line:
    mov al, [es:UI_HELP_ROW]
    mov [es:UI_ROW], al
    mov bl, al
    sub bl, UI_FIRST_ROW
    mov si, [es:UI_HELP_PTR]
    inc al
    cmp al, [es:UI_HELP_END]
    jb .more
    xor al, al
    cmp si, UI_PANES                 ; live panes keep their own height
    jb .more
    mov byte [es:UI_HELP_END], UI_FIRST_ROW + UI_HINT_ROWS
.more:
    mov [es:UI_HELP_ROW], al
    mov byte [es:UI_INK_XOR], 0
    mov byte [es:UI_LENGTH], UI_PANE_WIDTH
    mov di, UI_LINE
    mov cx, UI_PANE_WIDTH
    mov al, ' '
    rep stosb
    mov di, UI_LINE
    call .compose
    mov dl, UI_PANE
    ret
.compose:
    cmp si, UI_PANES
    jae .text
    jmp [ui_panes+si]
; Handlers get BL=line and ES:DI=blank line, and return AL=attribute.
; A hint is a list of NUL-terminated lines. See UI_HINT for the codes.
.text:
    mov dh, UI_TEXT
    cmp byte [si], UI_HINT_END
    je .ready
.char:
    lodsb
    test al, al
    jz .end
    cmp al, ' '
    jb .code
    stosb
    jmp short .char
.code:
    or al, UI_TEXT
    mov dh, al
    jmp short .char
.end:
    mov [es:UI_HELP_PTR], si
.ready:
    mov al, dh
    ret

; Format an Info field in the second half of UI_LINE, then move its label
; to the left edge of the pane and its value to the right edge.
ui_info:
    xor bh, bh
    shl bx, 1
    mov si, [info_items + bx]
    test si, si                      ; a gap between two groups
    jz .done
    mov di, UI_LINE + MENU_FIELD
    call info_line
    mov si, UI_LINE + MENU_FIELD
    mov di, UI_LINE
.label:
    mov al, [es:si]
    inc si
    cmp al, ':'
    je .value
    stosb
    jmp short .label
.value:
    mov bx, UI_LINE + 2 * MENU_FIELD
    mov di, UI_LINE + UI_PANE_WIDTH
    call ui_right_field
    mov byte [es:di-1], UI_TOGGLE
    mov byte [es:UI_INK_XOR], UI_TEXT ^ UI_VALUE
.done:
    mov al, UI_TEXT
    ret

; ES:SI=space before a value, ES:BX=end of its padded field. Copy the value
; to end just before ES:DI -> DI=first character. Clobbers AL/BX.
ui_right_field:
    dec bx
    cmp byte [es:bx], ' '
    je ui_right_field
.copy:
    dec di
    mov al, [es:bx]
    mov [es:di], al
    dec bx
    cmp bx, si
    ja .copy
    ret

; The assignment last reported by Smart IO. The mode is the effective one,
; including FAT write protection.
ui_slot:
    cmp byte [es:SD_KNOWN], SD_VALID
    jne ui_failure
    mov dl, bl
    cmp dl, 7                        ; the rest erases a longer Info pane
    ja .blank
    call drive_status
    mov si, ui_image_label
    test dl, dl
    jz .label
    cmp dl, 1
    je .filename
    mov si, ui_access_label
    cmp dl, 3
    je .label
    cmp dl, 4
    je .mode
    cmp dl, 6
    jb .blank
    cmp al, SD_RO
    jb .blank
    cmp al, SD_RW
    ja .blank
    mov si, ui_capacity_label
    cmp dl, 6
    je .label
    xor bx, bx
    mov bl, [es:SD_DRIVE]
    cmp bl, SD_DRIVE_C
    je .megabytes
    mov bl, [ss:SD_MEDIA+bx]
    shl bx, 1
    mov si, [ui_capacities+bx]
    jmp short .text
.filename:
    mov si, ui_none
    test al, al
    jz .text
    inc bx
    mov cx, SD_NAME - 1
.copy:
    mov al, [ss:bx]
    inc bx
    test al, al
    jz .blank
    stosb
    loop .copy
    jmp short .blank
.megabytes:
    mov ax, [ss:HD_TOTAL + 1]        ; sectors / 256
    add ax, 4                        ; a disk is cut to whole cylinders
    mov cl, 3
    shr ax, cl
    mov cl, 100
    div cl
    mov cl, ah
    mov si, UI_LINE                  ; no leading zeros
    call .digit
    mov al, cl
    aam
    push ax
    mov al, ah
    call .digit
    pop ax
    call .write
    mov si, ui_megabytes
    jmp short .text
.digit:                              ; AL=digit, DI > SI once one was written
    test al, al
    jnz .write
    cmp di, si
    je .done
.write:
    add al, '0'
    stosb
.done:
    ret
.mode:
    xor ah, ah
    shl ax, 1
    mov bx, ax
    mov si, [ui_modes + bx]
.text:
    call ui_copy
.blank:
    mov al, UI_VALUE
    ret
.label:
    call ui_copy
    mov al, UI_TEXT
    ret

; A failed request returns to the main menu. Say what went wrong, then
; what to do about it when the BIOS knows.
ui_failure:
    test bl, bl
    jnz .hint
    inc bl
    mov al, PAGE_SD_ERROR
    call boot_status_line
    mov al, UI_ERROR
    ret
.hint:
    sub bl, 2
    jb .done
    call boot_status_hint            ; preserves BL
    cmp si, sd_blank
    je .done
    dec bl
    jz ui_slot.text
    jns .done
    mov si, ui_fix
    jmp short ui_slot.label
.done:
    mov al, UI_TEXT
    ret

; Every page: title, menu (zero on full-width pages), Enter verb of a
; full-width page and the result of Esc. Indexed by PAGE_*.
UI_PAGE_MENU  equ 2
UI_PAGE_ENTER equ 4
UI_PAGE_ESC   equ 6
ui_pages:
    dw ui_main,          ui_menu_root,   0,          ui_exit    ; PAGE_MENU
    dw 0, 0, 0, 0                                               ; PAGE_POST (terminal)
    dw ui_erase,         ui_menu_erase,  0,          ui_cancel  ; PAGE_CONFIRM
    dw memory_title,     0,              0,          ui_stop    ; PAGE_TEST
    dw memory_title,     0,              0,          ui_back    ; PAGE_RESULT
    dw ui_diag_title,    ui_menu_diag,   0,          ui_back    ; PAGE_DIAGNOSTICS
    dw memory_title,     0,              0,          ui_back    ; PAGE_CANCELLED
    dw menu_irq_title,   0,              0,          0          ; PAGE_IRQ_TEST
    dw menu_irq_title,   0,              0,          ui_back    ; PAGE_IRQ_RESULT
    dw ui_images,        0,              ui_mount,   ui_back    ; PAGE_IMAGES
    dw 0, 0, 0, 0                                               ; PAGE_SD_BUSY
    dw ui_main,          ui_menu_root,   0,          ui_back    ; PAGE_SD_ERROR
    dw ui_drive,         ui_menu_drive,  0,          ui_back    ; PAGE_DRIVE
    dw ui_restart_title, ui_menu_exit,   0,          ui_cancel  ; PAGE_EXIT
%if $ - ui_pages != 8 * (PAGE_EXIT + 1)
    %error Page table does not match PAGE_*
%endif

; State byte with the selected index, item count, then label, Enter verb
; (zero hides the hint) and pane for each item. Confirmations start with
; Cancel, see boot_page.
UI_MENU_COUNT equ 2
UI_MENU_ITEMS equ 3
UI_ITEM_VERB  equ 2
UI_ITEM_PANE  equ 4
UI_ITEM_SIZE  equ 6
ui_menu_root:
    dw MENU_SELECTED
    db MENU_ITEMS
    dw ui_slot_a,   ui_open,       UI_PANE_SLOT
    dw ui_slot_b,   ui_open,       UI_PANE_SLOT
    dw ui_slot_c,   ui_open,       UI_PANE_SLOT
    dw ui_diag,     ui_open,       ui_diag_hint
    dw ui_about,    0,             UI_PANE_INFO
    dw ui_leave,    ui_exit,       ui_exit_hint
%if ($ - ui_menu_root - UI_MENU_ITEMS) / UI_ITEM_SIZE != MENU_ITEMS
    %error Main menu does not match MENU_ITEMS
%endif
ui_menu_diag:
    dw DIAG_ITEM
    db DIAG_ITEMS
    dw ui_ram,      ui_open,       ui_memory_hint
    dw ui_irq_name, ui_test,       ui_irq_hint
ui_menu_drive:
    dw DRIVE_ITEM
    db 3
    dw ui_select,   ui_open,       UI_PANE_SLOT
    dw ui_access,   ui_toggle,     UI_PANE_SLOT
    dw ui_eject,    ui_eject,      UI_PANE_SLOT
ui_menu_exit:
    dw UI_CHOICE
    db 2
    dw ui_cancel,   ui_cancel,     ui_restart_hint
    dw ui_restart,  ui_restart,    ui_restart_hint
ui_menu_erase:
    dw UI_CHOICE
    db 2
    dw ui_cancel,   ui_cancel,     ui_erase_hint
    dw ui_test_ram, ui_test_ram,   ui_erase_hint

; A pane is either a hint in ROM or one of these live views.
UI_PANE_INFO  equ 0
UI_PANE_SLOT  equ 2
UI_PANE_ERROR equ 4
UI_PANES      equ 6
ui_panes: dw ui_info, ui_slot, ui_failure
ui_pane_ends: dw UI_FIRST_ROW + INFO_ITEM_COUNT, UI_FIRST_ROW + UI_HINT_ROWS
              dw UI_FIRST_ROW + UI_HINT_ROWS

ui_main: db 'BIOS SETUP',0
ui_diag_title: db 'DIAGNOSTICS',0
ui_erase: db 'ERASE RAM?',0
ui_drive: db 'DRIVE A',0
ui_images: db 'DRIVE A: SELECT IMAGE',0
ui_badge_running: db UI_KEY,' RUNNING ',0
ui_badge_stopped: db UI_KEY,' STOPPED ',0
ui_badge_pass:    db UI_PASS,' PASS ',0
ui_badge_fail:    db UI_ALERT,' FAIL ',0
ui_badge_timeout: db UI_ALERT,' TIMEOUT ',0
ui_badge_skipped: db UI_ALERT,' NOT RUN ',0

ui_leave: db 'Exit & restart',0
ui_exit: db 'Exit',0
ui_restart: db 'Restart',0
ui_restart_title: db 'RESTART COMPUTER?',0
ui_diag: db 'Diagnostics',0
ui_ram: db 'Memory test',0
ui_irq_name: db 'IRQ test',0
ui_about: db 'Info',0
ui_slot_a: db 'Drive A',0
ui_slot_b: db 'Drive B',0
ui_slot_c: db 'Drive C',0
ui_select: db 'Select image',0
ui_access: db 'Access mode',0
ui_eject: db 'Eject',0
ui_open: db 'Open',0
ui_test: db 'Test',0
ui_toggle: db 'Toggle',0
ui_mount: db 'Mount',0
ui_back: db 'Back',0
ui_cancel: db 'Cancel',0
ui_stop: db 'Stop test',0
ui_test_ram: db 'Test RAM',0

ui_image_label: db 'Image',0
ui_access_label: db 'Access',0
ui_capacity_label: db 'Capacity',0
ui_none: db 'Empty',0
ui_megabytes: db ' MB',0
ui_modes: dw ui_unset, ui_readonly, ui_writable, ui_missing_image
ui_unset: db '-',0
ui_readonly: db 'Read only',0
ui_writable: db 'Read / write',0
ui_missing_image: db 'Unavailable',0
ui_fix: db 'What to do:',0

; Lines are black unless they start with {UI_BLUE,...} or {UI_RED,...}.
UI_BLUE       equ UI_VALUE & 0Fh
UI_RED        equ UI_ERROR & 0Fh
UI_HINT_END   equ 0FFh
%assign UI_HINT_LINE 0
%macro UI_HINT 1-*
    %if %0 > UI_HINT_ROWS
        %error Hint is too long for its pane
    %endif
    %rep %0
        %assign UI_HINT_LINE UI_HINT_LINE + 1
        ui_hint_ %+ UI_HINT_LINE:
        db %1, 0
        %ifstr %1
            %if $ - ui_hint_ %+ UI_HINT_LINE > UI_PANE_WIDTH + 1
                %error Hint line is too long for its pane
            %endif
        %elif $ - ui_hint_ %+ UI_HINT_LINE > UI_PANE_WIDTH + 2
            %error Hint line is too long for its pane
        %endif
        %rotate 1
    %endrep
    db UI_HINT_END
%endmacro
ui_exit_hint:
    UI_HINT {UI_BLUE,'Boot order'}, 'Drive A first,', 'then C if A', 'is empty.'
ui_restart_hint:
    UI_HINT {UI_BLUE,'Settings saved'}, 'The computer', 'will restart.'
ui_diag_hint:
    UI_HINT {UI_BLUE,'Hardware tests'}, 'Check RAM or test', 'timer interrupts.'
ui_memory_hint:
    UI_HINT {UI_RED,'Erases RAM'}, 'Checks each byte', 'for errors after', 'you confirm.'
ui_irq_hint:
    UI_HINT {UI_BLUE,'Timer IRQ0'}, 'Checks whether the', 'CPU receives all', '8 timer pulses.'
ui_erase_hint:
    UI_HINT 'The test writes to', 'all RAM. Stopping', 'it will not bring', 'the data back.'

%include "ui/diagnostics.inc"
%include "ui/post.inc"
%include "ui/list.inc"
