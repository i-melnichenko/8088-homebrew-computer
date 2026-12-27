; Image manager, a page of the menu: a list of all images and a key for every
; action.

; Read the images again and keep the selection inside the list.
open_list:
    mov bx, page_list
    mov [current], bx
    call all_images
    mov bx, page_list
    jnc .select
    cmp ah, IMAGES_NONE
    jne .failed
.select:
    mov ax, [count]
    sub ax, 1
    adc ax, 0                        ; stay at 0 in an empty list
    cmp [bx+PAGE.select], ax
    jbe .done
    mov [bx+PAGE.select], ax
.done:
    ret
.failed:
    mov word [current], page_main
    jmp set_fault

; The same with the image `name` selected.
show_image:
    call open_list
    call find_image                  ; BX
    jc .done
    mov [page_list + PAGE.select], bx
.done:
    ret

list_enter:
    mov si, mount_open
    jmp short list_run
; AH=scan code.
list_key:
    mov si, delete_open
    cmp ah, KEY_DELETE
    je list_run
    mov bl, ah
    sub bl, KEY_F1
    cmp bl, (list_actions.end - list_actions) / 2
    jae list_run.done
    xor bh, bh
    shl bx, 1
    mov si, [list_actions+bx]
; SI=action. Call it with BX=selected image.
list_run:
    mov bx, [page_list + PAGE.select]
    cmp word [count], 0
    jne .run
    cmp si, new_open                 ; an empty list has nothing else to offer
    jne .done
.run:
    jmp si
.done:
    ret
; From F1 on, as in `list_keys`.
list_actions: dw eject_image, new_open, rename_open
.end:

; BX=index -> `source`, SI=source. Preserves BX.
pick_image:
    call image_at
    call take_source
    mov si, source
    ret

; The same for an image that no drive holds. Leave the action otherwise.
pick_free:
    call pick_image
    call source_held
    jc .held
    ret
.held:
    pop ax                           ; return address
image_fault:
    mov word [current], page_list
    jmp show_fault

; Start on the drive that holds the image, or on B.
mount_open:
    call pick_image
    cmp bx, [floppies]
    jae .hard_disk
    call image_drive                 ; AL, BX=record
    mov dx, 2
    jc .open
    shl ax, 1
    mov dx, ax
    cmp byte [bx], DRIVE_READONLY
    jne .open
    inc dx
.open:
    mov bx, page_mount
    mov [bx+PAGE.select], dx
    jmp open_page
.hard_disk:
    mov word [note], new_hard_hint
    ret

; BX=item: both modes of A, then of B.
mount_enter:
    mov word [current], page_list
    mov dx, DRIVE_WRITABLE << 8 | BIOS_SMART_WRITABLE
    shr bx, 1
    jnc .mode
    mov dx, DRIVE_READONLY << 8 | BIOS_SMART_READONLY
.mode:
    mov [drive], bl
    push dx
    mov di, source
    mov bx, [page_list + PAGE.select]
    and bx, ~(IMAGES_PAGE - 1)       ; its page, the floppies come first
    call mount_image
    pop dx
    jc set_fault
    call drive_record                ; BX
    cmp [bx], dh                     ; writable unless it was in this drive before
    je .done
    mov bl, dl
    call drive_action
    jc set_fault
.done:
    ret

eject_image:
    call pick_image
    call image_drive                 ; AL
    mov si, err_not_held
    mov di, 0                        ; keeps CF
    jc show_fault
    cmp al, DRIVE_C
    je .hard_disk
    mov [drive], al
    mov bl, BIOS_SMART_EJECT
    call drive_action
    jc set_fault
    ret
.hard_disk:
    mov si, err_used
    mov di, fix_setup
    jmp show_fault

new_open:
    mov bx, page_new
    jmp open_page

rename_open:
    call pick_free
    call new_clear
    mov si, source
    call length
    sub cx, 4                        ; without .IMG
    mov bx, page_rename
    mov [bx+PAGE.select], cx
    mov di, name
    rep movsb
    jmp open_page
rename_start:
    call new_extension
    mov al, RENAME_IMAGE
    call change_image
    jc image_fault
    jmp show_image

delete_open:
    call pick_free
    mov bx, page_delete
    mov word [bx+PAGE.select], 0
    jmp open_page
delete_enter:
    test bx, bx
    mov bx, page_list
    jz open_page
    mov word [current], page_deleting
    call draw
    call present
    mov al, DELETE_IMAGE
    call change_image
    jc image_fault
    jmp open_list

; Drawing.

pane_mount:
    mov ax, [bx+PAGE.select]
    shr ax, 1
    mov [drive], al
    mov di, CELL(2, PANE_COL)
    call draw_source
    mov si, label_now
    mov di, CELL(5, PANE_COL)
    jmp pane_drive

draw_images:
    cmp word [count], 0
    jne .list
    mov si, hint_empty
    mov di, CELL(2, 1)
    jmp label
; Move the window only as far as the selection needs it.
.list:
    mov dx, [top]
    mov ax, [bx+PAGE.select]
    cmp ax, dx
    jae .below
    mov dx, ax
.below:
    sub ax, LIST_ROWS - 1
    cmp ax, dx
    jle .above
    mov dx, ax
.above:
    mov ax, [count]                  ; no empty rows at the end of a long list
    sub ax, LIST_ROWS
    jns .full
    xor ax, ax
.full:
    cmp dx, ax
    jbe .move
    mov dx, ax
.move:
    mov ax, dx
    xchg ax, [top]
    neg ax
    add ax, dx
    cmp [drawn], bx                  ; another page is on the display
    jne .rows
    mov [scroll], ax
.rows:
    push bx
    push dx
    mov bx, dx
    call image_at                    ; SI
    pop dx
    pop bx
    mov di, CELL(2, 0)
.next:
    mov cx, COLS
    call item_row                    ; AH=color
    push si
    push di
    add di, 6
    mov cx, NAME_SIZE
    call put_name
    pop di
    pop si
    call image_row
    add si, NAME_SIZE
    add di, COLS * 2
    inc dx
    cmp dx, [count]
    jae .bar
    cmp di, CELL(2 + LIST_ROWS, 0)
    jb .next

; Position in a list that needs more than one screen. BX=page.
.bar:
    mov cx, [count]
    cmp cx, LIST_ROWS
    jbe .done
    dec cx
    mov ax, LIST_ROWS - 3
    mul word [bx+PAGE.select]
    div cx                           ; AX=row of the mark
    mov di, CELL(2, COLS - 1)
    mov word [di], INK_RULE << 8 | 1Eh
    mov cx, LIST_ROWS - 2
.track:
    add di, COLS * 2
    mov word [di], INK_RULE << 8 | 0B0h
    sub ax, 1
    jnc .light
    mov byte [di], 0DBh
    mov ah, 7Fh                      ; only one
.light:
    loop .track
    mov word [di+COLS*2], INK_RULE << 8 | 1Fh
.done:
    ret

; Drive and access of an image, or the kind of a hard disk. SI=name, DX=index,
; DI=row, AH=color of the name. Clobbers AX/CX/BP.
image_row:
    cmp ah, INK_BAR
    je .color
    mov ah, INK_VALUE
.color:
    push bx
    push si
    push di
    push ax
    push di
    call list_tag                    ; DI, BX=record
    mov bp, di
    pop di
    pop ax
    test bp, bp
    jz .done
    add di, RIGHT_COL * 2
    cmp bp, tag_hard_disk
    je .tag
    cmp byte [bx], DRIVE_READONLY
    jne .tag
    mov si, tag_read_only
    call put_right
.tag:
    mov si, bp
    call put_right
.done:
    pop di
    pop si
    pop bx
    ret

tag_read_only: db ', read only',0
err_not_held:  db 'Not in a drive',0
hint_empty:    db 'No images in the card root. Press F2.',0

section .bss
top:    resw 1                           ; first image on the display
scroll: resw 1                           ; rows to move the list before the next page
drawn:  resw 1                           ; page on the display
section .text
