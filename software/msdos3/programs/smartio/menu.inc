; Full-screen menu in the style of the BIOS. One page at a time: a menu with
; a pane, a question, a list or a text field.
struc PAGE
.title:  resw 1
.items:  resw 1                      ; pairs of text and Enter verb, 0=full width
.count:  resw 1                      ; items, or the Enter verb of a full-width page
.draw:   resw 1                      ; pane or full-width body
.enter:  resw 1                      ; BX=selected item
.back:   resw 1                      ; page after Esc, 0=leave the program
.esc:    resw 1
.bar:    resw 1                      ; title attribute
.select: resw 1                      ; selected item, kept between visits
endstruc

KEY_F1     equ 3Bh                   ; scan codes, F2 to F10 follow
KEY_DELETE equ 53h

menu:
    call screen_open
    mov si, need_video
    jc fail
    mov ax, 2524h                    ; DOS restores 23h and 24h on exit
    mov dx, critical
    int 21h
    mov ax, 2523h
    mov dx, critical.ignore
    int 21h
    mov word [current], page_main
    mov word [fault], 0
    mov word [note], 0
    mov word [top], 0
    mov word [scroll], 0
    mov word [drawn], 0
    mov byte [net], 0
    mov byte [net+NET_SSID], 0
    mov byte [net+NET_ADDRESS], 0
    mov byte [net+NET_SIGNAL], 0
    mov di, drives
    mov cx, (DRIVES + 1) * DRIVE_SIZE
    xor al, al                       ; DRIVE_EMPTY
    rep stosb
    call read_drives
    jnc .redraw
    call set_fault
.redraw:
    call poll_soon
.draw:
    call draw
    call present
.idle:
    mov ah, 1
    int 16h
    jnz .key
    call poll_net
    jc .idle
    jmp short .draw
.key:
    xor ax, ax
    int 16h
    call handle_key
    jmp short .redraw

; Fail the DOS call. The next access to the drive reports the problem again.
critical:
    mov al, 3
.ignore:
    iret

; AH=status of a failed request.
set_fault:
    call smart_error
; SI=red text, DI=advice or 0.
show_fault:
    mov [fault], si
    mov [advice], di
    ret

; The network status is live beside Wi-Fi items. CF=1 if nothing was read.
poll_net:
    mov bx, [current]
    cmp bx, page_wifi
    je .shown
    cmp bx, page_main
    jne .none
    cmp word [page_main + PAGE.select], MAIN_WIFI
    jne .none
.shown:
    call ticks
    sub ax, [polled]
    cmp ax, WAIT_TICKS
    jb .none
    call ticks
    mov [polled], ax
    call read_net
    jc .failed
    cmp byte [net], NET_FAILED
    jb .state
    call net_state                   ; the module reports it only once
    xor di, di
    call show_fault
    jmp short .read
.state:
    cmp byte [net], NET_RESULTS
    jne .read
    cmp word [current], page_wifi
    jne .read
    call read_networks
    jc .failed
    mov word [page_networks + PAGE.select], 0
    mov word [current], page_networks
    jmp short .read
.failed:
    call set_fault
.read:
    clc
    ret
.none:
    stc
    ret

poll_soon:
    call ticks
    sub ax, WAIT_TICKS
    mov [polled], ax
    ret

ticks:
    push ds
    xor ax, ax
    mov ds, ax
    mov ax, [046Ch]
    pop ds
    ret

; AX=key. The page with the previous selection is already on the display.
handle_key:
    mov word [fault], 0
    mov word [note], 0
    mov bx, [current]
    cmp al, 27
    je .escape
    cmp word [bx+PAGE.enter], edit_enter
    je edit_key
    cmp al, 13
    je .enter
    call count_items                 ; CX
    mov dx, [bx+PAGE.select]
    dec cx                           ; last item
    js .action                       ; an empty list
    cmp ah, 48h
    je .up
    cmp ah, 50h
    je .down
    cmp ah, 49h
    je .page_up
    cmp ah, 51h
    je .page_down
    cmp ah, 47h
    je .first
    cmp ah, 4Fh
    je .last
.action:
    cmp bx, page_list
    je list_key
.done:
    ret
.up:
    dec dx
    jns .select
.last:
    mov dx, cx
.select:
    mov [bx+PAGE.select], dx
    ret
.down:
    cmp dx, cx
    inc dx
    jb .select
.first:
    xor dx, dx
    jmp short .select
.page_up:
    sub dx, LIST_ROWS
    jns .select
    jmp short .first
.page_down:
    add dx, LIST_ROWS
    cmp dx, cx
    jb .select
    jmp short .last
.enter:
    call page_busy
    je .done
    mov si, [bx+PAGE.enter]
    mov bx, [bx+PAGE.select]
    jmp si
.escape:
    call wipe_command
    call page_busy
    jne .back
    cmp byte [net], NET_CONNECTING
    jne .back
    mov al, NET_DISCONNECT
    jmp wifi_action
.back:
    mov bx, [bx+PAGE.back]
    test bx, bx
    jnz open_page
    call screen_close
    jmp done

; BX=page.
open_page:
    mov [current], bx
    ret

; ZF=1 if the page waits for a scan, a connection or an image. Preserves BX.
page_busy:
    cmp bx, page_create
    je .done
    cmp bx, page_deleting
    je .done
    cmp bx, page_wifi
    jne .done
    call net_busy
.done:
    ret

; BX=page -> CX=number of items.
count_items:
    mov cx, [bx+PAGE.count]
    cmp word [bx+PAGE.items], 0
    jne .done
    mov cx, [count]
    cmp bx, page_networks
    jne .done
    mov cl, [networks]
    xor ch, ch
.done:
    ret

; Enter. BX=selected item.

main_enter:
    test bx, bx
    jz open_list
    dec bx
    mov bx, page_wifi
    jz open_page
    mov bx, page_ota
    mov word [bx+PAGE.select], 0
    jmp open_page

new_enter:
    shl bx, 1
    shl bx, 1
    mov ax, [new_sizes+bx]
    mov [new_size], ax
    mov ax, [new_sizes+bx+2]
    mov [new_size+2], ax
    call new_clear
    mov bx, page_name
    jmp edit_open
new_start:
    call new_extension
    mov word [current], page_create
    mov word [new_show], new_draw
    call new_create
    jc .failed
    call show_image
    cmp byte [drive], DRIVE_C
    jne .done
    mov word [note], new_hard_hint
    ret
.failed:
    mov word [current], page_new
    cmp si, new_stopped
    je .done
    call name_error
    jmp show_fault
.done:
    ret

; Show the progress. CF=1 after Esc.
new_draw:
    call draw
    call present
.next:
    mov ah, 1
    int 16h
    clc
    jz .done
    xor ax, ax
    int 16h
    cmp al, 27
    jne .next
    stc
.done:
    ret

wifi_enter:
    cmp bl, NET_FORGET - 1
    ja .other
    lea ax, [bx+1]                   ; the items follow the order of the actions
    jb wifi_action
    mov word [page_forget + PAGE.select], 0
    mov bx, page_forget
    jmp open_page
.other:
    call wipe_command
    mov byte [locked], 0
    mov bx, page_ssid
    jmp short edit_open

; AL=action. A name and a password are ready in `command` for Join.
wifi_action:
    mov word [current], page_wifi
    call net_action
    jc set_fault
    ret

networks_enter:
    mov ax, NETWORK_SIZE
    mul bx
    add ax, networks + 1
    mov si, ax
    mov di, command + COMMAND_SSID
    mov cx, SSID_SIZE
    rep movsb
    lodsb
    mov [locked], al
    test al, al
    mov al, NET_JOIN
    jz wifi_action                   ; an open network needs no password
    mov bx, page_password
edit_open:
    mov word [bx+PAGE.select], 0     ; length of the text
    jmp open_page

forget_enter:
    test bx, bx
    mov al, NET_FORGET
    jnz wifi_action
    mov bx, page_wifi
    jmp open_page

ota_enter:
    mov word [current], page_main
    test bx, bx
    jz .done
    call ota_start
    jc set_fault
    jmp ota_wait                     ; the display belongs to the module now
.done:
    ret

; Text fields. BX=page, AL=character. A network is part of `command`.
edit_key:
    mov di, name
    mov cx, NEW_NAME_MAX
    cmp bx, page_name
    je .upper
    cmp bx, page_rename
    je .upper
    mov di, command + COMMAND_SSID
    mov cx, SSID_SIZE - 1
    cmp bx, page_ssid
    je .field
    mov di, command + COMMAND_PASSWORD
    mov cx, PASSWORD_MAX
    jmp short .field
.upper:
    call upcase
.field:
    mov si, [bx+PAGE.select]
    cmp al, 13
    je edit_enter
    cmp al, 8
    je .erase
    cmp al, ' '
    jb .done
    cmp al, '~'
    ja .done
    cmp si, cx
    jae .done
    add di, si
    mov [di], al
    inc word [bx+PAGE.select]
.done:
    ret
.erase:
    test si, si
    jz .done
    dec si
    mov [bx+PAGE.select], si
    add di, si
    mov byte [di], 0
    ret
; SI=length.
edit_enter:
    cmp bx, page_name
    jne .rename
    test si, si
    jz edit_key.done
    jmp new_start
.rename:
    cmp bx, page_rename
    jne .network
    test si, si
    jz edit_key.done
    jmp rename_start
.network:
    cmp bx, page_ssid
    jne .password
    test si, si
    jz edit_key.done
    mov bx, page_password
    jmp edit_open
.password:
    cmp si, PASSWORD_MIN
    jae .join
    test si, si
    jnz edit_key.done
    cmp byte [locked], 0
    jne edit_key.done
.join:
    mov al, NET_JOIN
    jmp wifi_action

; Drawing.

draw:
    mov di, page
    mov bp, INK_BAR << 8 | ' '
    mov bx, [current]
    push bp
    mov bp, [bx+PAGE.bar]
    mov cx, COLS
    call fill
    mov bp, INK_TEXT << 8 | ' '
    mov cx, CELLS - 2 * COLS
    call fill
    pop bp
    mov cx, COLS
    call fill

    mov si, [bx+PAGE.title]
    mov ah, [bx+PAGE.bar+1]
    mov di, CELL(0, 1)
    call put
    mov di, CELL(1, 0)
    mov si, badge_error
    mov ah, INK_ALERT
    cmp word [fault], 0
    jne .badge
    call page_busy
    jne .shortcuts
    mov si, badge_busy
    mov ah, INK_KEY
.badge:
    call put_right

.shortcuts:
    cmp bx, page_list
    je .functions
    mov si, [bx+PAGE.count]          ; verb of a full-width page
    cmp word [bx+PAGE.items], 0
    je .verb
    call selected_item
    mov si, [si+2]
.verb:
    call page_busy
    je .escape
    push si
    mov si, key_enter
    mov ah, INK_KEY
    mov di, CELL(24, 1)
    call put
    pop si
    mov ah, INK_BAR
    call put
    jmp short .escape
.functions:
    mov si, list_keys
    mov di, CELL(24, 1)
.function:
    mov ah, INK_KEY
    call put
    mov ah, INK_BAR
    call put
    add di, 2
    cmp byte [si], 0
    jne .function
.escape:
    mov si, [bx+PAGE.esc]
    cmp bx, page_wifi
    jne .back
    cmp byte [net], NET_CONNECTING
    jne .back
    mov si, verb_cancel
.back:
    test si, si                      ; nothing stops a delete
    jz .items
    mov ah, INK_BAR
    mov di, CELL(24, RIGHT_COL + 1)
    call put_right
    mov si, key_escape
    mov ah, INK_KEY
    call put_right

.items:
    cmp word [bx+PAGE.items], 0
    je .message
    mov di, CELL(1, RULE_COL)
    mov cx, ROWS - 2
.rule:
    mov word [di], INK_RULE << 8 | 0B3h
    add di, COLS * 2
    loop .rule
    mov si, [bx+PAGE.items]
    mov di, CELL(2, 0)
    xor dx, dx
.item:
    mov cx, RULE_COL
    call item_row
    push si
    push di
    mov si, [si]
    add di, 6
    call put
    pop di
    pop si
    add si, 4
    add di, 2 * COLS * 2
    inc dx
    cmp dx, [bx+PAGE.count]
    jb .item
    cmp word [fault], 0
    jne pane_fault
.body:
    jmp [bx+PAGE.draw]
; Without a pane the fault or a note gets the row above the keys.
.message:
    mov di, CELL(ROWS - 2, 1)
    mov ah, INK_VALUE
    mov si, [note]
    cmp word [fault], 0
    je .text
    mov si, [fault]
    mov ah, INK_ERROR
    call put
    mov ah, INK_TEXT
    mov si, [advice]
    test si, si
    jz .body
    mov word [di], INK_TEXT << 8 | '.'
    add di, 4
.text:
    test si, si
    jz .body
    call put
    jmp short .body

; BX=page -> SI=pair of the selected item.
selected_item:
    mov si, [bx+PAGE.select]
    shl si, 1
    shl si, 1
    add si, [bx+PAGE.items]
    ret

; DX=item, DI=start of its row, CX=width. Draw the pointer and the bar of the
; selected one. AH=color of its text. Clobbers AL/CX.
item_row:
    mov ah, INK_TEXT
    cmp dx, [bx+PAGE.select]
    jne .done
    push di
    mov ax, INK_BAR << 8 | ' '
    rep stosw
    pop di
    mov byte [di+2], 10h
.done:
    ret

pane_fault:
    mov si, [fault]
    mov ah, INK_ERROR
    mov di, CELL(2, PANE_COL)
    call put
    cmp word [advice], 0
    je .done
    mov si, what_to_do
    mov ah, INK_TEXT
    mov di, CELL(4, PANE_COL)
    call put
    mov si, [advice]
    mov ah, INK_VALUE
    mov di, CELL(5, PANE_COL)
    call put
.done:
    ret

pane_main:
    mov bx, [bx+PAGE.select]
    cmp bl, MAIN_WIFI
    jb pane_drives
    je pane_net
    mov si, hint_update
; SI=lines, each an attribute and ASCIZ, then 0.
pane_text:
    mov di, CELL(2, PANE_COL)
.line:
    lodsb
    test al, al
    jz .done
    mov ah, al
    push di
    call put
    pop di
    add di, COLS * 2
    jmp short .line
.done:
    ret
pane_forget:
    mov si, hint_forget
    jmp short pane_text
pane_ota:
    mov si, hint_ota
    jmp short pane_text
pane_new:
    mov si, hint_floppy
    cmp word [bx+PAGE.select], NEW_FLOPPIES
    jb pane_text
    mov si, hint_hard_disk
    jmp short pane_text

pane_drives:
    mov byte [drive], 0
    mov di, CELL(2, PANE_COL)
.next:
    mov si, label_drive
    call pane_drive
    inc byte [drive]
    cmp byte [drive], DRIVES
    jb .next
    ret

; Label with the letter as its last character, image and access of `drive`.
; SI=label, DI=cell. Move DI four rows down. Clobbers AX/BX/CX/SI.
pane_drive:
    call length
    mov bx, cx
    mov al, [drive]
    add al, 'A'
    mov [si+bx-1], al
    push di
    push di
    push di
    call label
    pop di
    add di, COLS * 2
    call drive_record                ; BX
    lea si, [bx+1]
    mov ah, INK_VALUE
    call value
    pop di
    add di, 2 * COLS * 2
    cmp byte [bx], DRIVE_EMPTY
    je .done
    call access_text
    mov ah, INK_VALUE
    cmp si, err_image
    jne .access
    mov ah, INK_ERROR
.access:
    call put
.done:
    pop di
    add di, 4 * COLS * 2
    ret

pane_net:
    mov si, label_status
    mov di, CELL(2, PANE_COL)
    call label
    mov si, label_network
    mov di, CELL(5, PANE_COL)
    call label
    mov si, label_address
    mov di, CELL(9, PANE_COL)
    call label
    mov si, label_signal
    mov di, CELL(12, PANE_COL)
    call label
    call net_state
    mov ah, INK_VALUE
    mov di, CELL(3, PANE_COL)
    call put
    mov si, net + NET_SSID           ; up to 32 characters on two rows
    mov di, CELL(6, PANE_COL)
    call value
    mov cx, PANE_WIDTH
    mov di, CELL(7, PANE_COL)
    call put_name
    mov si, net + NET_ADDRESS
    mov di, CELL(10, PANE_COL)
    call value
    mov si, net + NET_SIGNAL
    mov di, CELL(13, PANE_COL)
; SI=text or an empty string, DI=cell. AH=color.
value:
    cmp byte [si], 0
    jne .set
    push si
    mov si, tag_none
    call put
    pop si
    ret
.set:
    mov cx, PANE_WIDTH
    jmp put_name

label:
    mov ah, INK_TEXT
    jmp put

pane_delete:
    mov di, CELL(2, PANE_COL)
    call draw_source
    mov si, hint_erase
    mov di, CELL(5, PANE_COL)
    jmp pane_text.line

; Lists use one row per entry and the full width.
draw_networks:
    mov si, networks + 1
    mov di, CELL(2, 0)
    xor dx, dx
.next:
    xor bp, bp
    cmp byte [si+SSID_SIZE], 0
    je .open
    mov bp, tag_key
.open:
    mov cx, SSID_SIZE
    call list_row
    add si, NETWORK_SIZE
    inc dl
    cmp dl, [networks]
    jb .next
    ret

; SI=name of at most CX bytes, BP=tag or 0, DX=item, DI=row. Advance DI.
list_row:
    push cx
    mov cx, COLS
    call item_row
    pop cx
    push si
    push di
    push di
    add di, 6
    call put_name
    pop di
    test bp, bp
    jz .done
    cmp ah, INK_BAR
    je .tag
    mov ah, INK_VALUE
.tag:
    mov si, bp
    add di, (RIGHT_COL + 1) * 2
    call put_right
.done:
    pop di
    pop si
    add di, COLS * 2
    ret

draw_password:
    mov si, command + COMMAND_SSID
    mov di, CELL(3, 1)
    mov cx, SSID_SIZE
    mov ah, INK_VALUE
    call put_name
    mov si, label_network
    mov di, CELL(2, 1)
    call label
    mov si, hint_password
    cmp byte [locked], 0
    jne .hint
    mov si, hint_no_password
.hint:
    mov di, CELL(8, 1)
    call label
    call field
    mov cx, [bx+PAGE.select]
    jcxz .cursor
    cmp cx, RIGHT_COL - 2
    jbe .stars
    mov cx, RIGHT_COL - 2
.stars:
    mov al, '*'
    rep stosw
.cursor:
    mov al, '_'
    stosw
    ret

draw_rename:
    mov di, CELL(2, 1)
    call draw_source
    jmp short draw_name.field
draw_name:
    call draw_type
.field:
    mov si, hint_name
    mov di, CELL(8, 1)
    call label
    call field
    mov si, name
    call put
    jmp short draw_password.cursor

draw_ssid:
    mov si, hint_ssid
    mov di, CELL(8, 1)
    call label
    call field
    mov si, command + COMMAND_SSID
    call put
    jmp short draw_password.cursor

; What the new image will be. Clobbers AX/SI/DI.
draw_type:
    mov si, label_type
    mov di, CELL(2, 1)
    call label
    push bx
    mov bx, page_new
    call selected_item
    pop bx
    mov si, [si]
    mov ah, INK_VALUE
    mov di, CELL(3, 1)
    jmp put

; The image to change and its label. DI=cell. Clobbers AX/SI/DI.
draw_source:
    push di
    mov si, label_image
    call label
    pop di
    add di, COLS * 2
    mov si, source
    mov ah, INK_VALUE
    jmp put

draw_deleting:
    mov di, CELL(2, 1)
    call draw_source
    mov si, hint_deleting
    mov di, CELL(5, 1)
    jmp label

draw_create:
    call draw_type
    mov si, label_image
    mov di, CELL(5, 1)
    call label
    mov si, name
    mov ah, INK_VALUE
    mov di, CELL(6, 1)
    call put
    mov di, CELL(9, 1)
    mov ax, INK_VALUE << 8 | 0B0h
    mov cx, NEW_FULL
    rep stosw
    mov di, CELL(9, 1)
    mov al, 0DBh
    mov cl, [new_level]
    rep stosw
    call new_percent
    mov ah, INK_VALUE
    mov di, CELL(9, RIGHT_COL + 1)
    jmp put_right

; Empty field -> DI=its first character, AH=color.
field:
    mov di, CELL(6, 1)
    mov ax, INK_FIELD << 8 | ' '
    mov cx, RIGHT_COL
    rep stosw
    mov di, CELL(6, 2)
    ret

; PAGE title, items, count or verb, draw, enter, back, esc, bar
%macro menu_page 8
    dw %1, %2, %3, %4, %5, %6, %7, %8 << 8 | ' ', 0
%endmacro
page_main:     menu_page title_main, items_main, MAIN_ITEMS, pane_main, main_enter, 0, verb_exit, INK_BAR
page_list:     menu_page title_list, 0, 0, draw_images, list_enter, page_main, 0, INK_BAR
page_mount:    menu_page title_mount, items_mount, 4, pane_mount, mount_enter, page_list, verb_cancel, INK_BAR
page_new:      menu_page title_new, items_new, NEW_SIZES, pane_new, new_enter, page_list, verb_back, INK_BAR
page_name:     menu_page title_name, 0, verb_create, draw_name, edit_enter, page_new, verb_cancel, INK_BAR
page_create:   menu_page title_new, 0, 0, draw_create, 0, 0, verb_cancel, INK_BAR
page_rename:   menu_page title_rename, 0, verb_rename, draw_rename, edit_enter, page_list, verb_cancel, INK_BAR
page_delete:   menu_page title_erase, items_delete, 2, pane_delete, delete_enter, page_list, verb_cancel, INK_ALERT
page_deleting: menu_page title_delete, 0, 0, draw_deleting, 0, 0, 0, INK_BAR
page_wifi:     menu_page title_wifi, items_wifi, 5, pane_net, wifi_enter, page_main, verb_back, INK_BAR
page_networks: menu_page title_networks, 0, verb_connect, draw_networks, networks_enter, page_wifi, verb_back, INK_BAR
page_ssid:     menu_page title_ssid, 0, verb_next, draw_ssid, edit_enter, page_wifi, verb_cancel, INK_BAR
page_password: menu_page title_password, 0, verb_connect, draw_password, edit_enter, page_wifi, verb_cancel, INK_BAR
page_forget:   menu_page title_forget, items_forget, 2, pane_forget, forget_enter, page_wifi, verb_cancel, INK_ALERT
page_ota:      menu_page title_ota, items_ota, 2, pane_ota, ota_enter, page_main, verb_cancel, INK_ALERT

items_main:   dw item_images, verb_open
MAIN_WIFI     equ ($ - items_main) / 4
              dw item_wifi, verb_open, item_ota, verb_open
MAIN_ITEMS    equ ($ - items_main) / 4
items_mount:  dw item_a_write, verb_mount, item_a_read, verb_mount
              dw item_b_write, verb_mount, item_b_read, verb_mount
items_new:    dw item_360, verb_next, item_720, verb_next, item_1440, verb_next
NEW_FLOPPIES  equ ($ - items_new) / 4
              dw item_10m, verb_next, item_20m, verb_next, item_32m, verb_next
              dw item_64m, verb_next, item_128m, verb_next, item_256m, verb_next
NEW_SIZES     equ ($ - items_new) / 4
new_sizes:    dd 360, 720, 1440
              dd 10 * 1024, 20 * 1024, 32 * 1024, 64 * 1024, 128 * 1024, 256 * 1024
%if $ - new_sizes != NEW_SIZES * 4
    %error Every new image needs a text and a size
%endif
items_wifi:   dw item_scan, verb_scan, item_saved, verb_connect, item_leave, item_leave
              dw item_forget, verb_open, item_other, verb_open
items_delete: dw verb_cancel, verb_cancel, verb_delete, verb_delete
items_forget: dw verb_cancel, verb_cancel, item_forget, verb_forget
items_ota:    dw verb_cancel, verb_cancel, item_start, item_start

title_main:     db 'SMART IO',0
title_list:     db 'IMAGES',0
title_mount:    db 'MOUNT IMAGE',0
title_new:      db 'NEW IMAGE',0
title_name:     db 'NEW IMAGE: NAME',0
title_rename:   db 'RENAME IMAGE',0
title_delete:   db 'DELETE IMAGE',0
title_erase:    db 'DELETE IMAGE?',0
title_wifi:     db 'WI-FI',0
title_networks: db 'WI-FI: SELECT NETWORK',0
title_ssid:     db 'WI-FI: NETWORK NAME',0
title_password: db 'WI-FI: PASSWORD',0
title_forget:   db 'FORGET NETWORK?',0
title_ota:      db 'OTA UPDATE?',0
item_images:    db 'Images',0
item_wifi:      db 'Wi-Fi',0
item_ota:       db 'OTA update',0
item_a_write:   db 'A: Read / write',0
item_a_read:    db 'A: Read only',0
item_b_write:   db 'B: Read / write',0
item_b_read:    db 'B: Read only',0
item_360:       db 'Floppy 360 KB',0
item_720:       db 'Floppy 720 KB',0
item_1440:      db 'Floppy 1.44 MB',0
item_10m:       db 'Hard disk 10 MB',0
item_20m:       db 'Hard disk 20 MB',0
item_32m:       db 'Hard disk 32 MB',0
item_64m:       db 'Hard disk 64 MB',0
item_128m:      db 'Hard disk 128 MB',0
item_256m:      db 'Hard disk 256 MB',0
item_scan:      db 'Scan networks',0
item_saved:     db 'Connect saved',0
item_leave:     db 'Disconnect',0
item_forget:    db 'Forget network',0
item_other:     db 'Other network',0
item_start:     db 'Start OTA',0
verb_open:      db 'Open',0
verb_mount:     db 'Mount',0
verb_create:    db 'Create',0
verb_rename:    db 'Rename',0
verb_delete:    db 'Delete',0
verb_scan:      db 'Scan',0
verb_connect:   db 'Connect',0
verb_forget:    db 'Forget',0
verb_next:      db 'Next',0
verb_exit:      db 'Exit',0
verb_back:      db 'Back',0
verb_cancel:    db 'Cancel',0
list_keys:      db 'Enter',0,'Mount',0,'F1',0,'Eject',0,'F2',0,'New',0,'F3',0,'Ren',0
                db 'Del',0,0,'Esc',0,0,0 ; these two need no verb
key_enter:      db 'Enter ',0
key_escape:     db 'Esc ',0
badge_error:    db ' ERROR ',0
badge_busy:     db ' BUSY ',0
what_to_do:     db 'What to do:',0
label_image:    db 'Image',0
label_drive:    db 'Drive A',0           ; the letter changes
label_now:      db 'Now in drive A',0
label_type:     db 'Type',0
label_status:   db 'Status',0
label_network:  db 'Network',0
label_address:  db 'IP address',0
label_signal:   db 'Signal',0
hint_name:        db '1-12 characters, .IMG is added',0
hint_ssid:        db '1-32 characters',0
hint_password:    db '8-63 characters',0
hint_no_password: db '8-63 characters, empty if none',0
hint_deleting:    db 'A large disk can take a minute.',0
hint_erase:
    db INK_ERROR, 'Cannot be undone',0
    db INK_TEXT, 'All files in the',0
    db INK_TEXT, 'image are lost.',0, 0
hint_floppy:
    db INK_VALUE, 'Formatted floppy',0
    db INK_TEXT, 'For drive A or B.',0, 0
hint_hard_disk:
    db INK_VALUE, 'Formatted disk',0
    db INK_TEXT, 'For drive C.',0, 0
hint_update:
    db INK_VALUE, 'Smart IO firmware',0
    db INK_TEXT, 'Upload an update',0
    db INK_TEXT, 'over Wi-Fi.',0, 0
hint_forget:
    db INK_VALUE, 'Saved network',0
    db INK_TEXT, 'Erases its name',0
    db INK_TEXT, 'and password.',0, 0
hint_ota:
    db INK_ERROR, 'Save your work',0
    db INK_TEXT, 'DOS stops here.',0
    db INK_TEXT, 'Smart IO restarts',0
    db INK_TEXT, 'and waits 5 min',0
    db INK_TEXT, 'for an upload. The',0
    db INK_TEXT, 'computer restarts',0
    db INK_TEXT, 'afterwards.',0
    db INK_ERROR, 'Keep power on.',0, 0

section .bss
current: resw 1                          ; page
fault:   resw 1                          ; red text or 0, until the next key
advice:  resw 1
note:    resw 1                          ; text without a fault or 0, until the next key
polled:  resw 1                          ; tick of the last status request
locked:  resb 1                          ; the chosen network has a password
section .text
