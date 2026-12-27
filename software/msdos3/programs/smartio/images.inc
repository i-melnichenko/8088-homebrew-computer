; Images on the card: list, mount, delete and rename. The module sends the list
; in pages of 16 names and selects by the index in the last page it sent.
IMAGES_PAGE  equ 16
IMAGES_NONE  equ 3                       ; statuses
IMAGES_LOST  equ 4                       ; no such image
LIST_MAX     equ 512                     ; the module looks at no more files
DELETE_IMAGE equ 8                       ; actions, as NEW_IMAGE
RENAME_IMAGE equ 9

; BX=0 for floppies, 1 for hard disks, plus 16 for every page -> `catalog`.
; CF=1 and AH=status on failure. Preserves BX/DI.
read_page:
    push bx
    push di
    mov di, catalog
    mov al, BIOS_SMART_IMAGES
    call request
    pop di
    pop bx
    ret

; All images, floppies first -> `images`, [count] and [floppies]. CF=1 and
; AH=status on failure, IMAGES_NONE without any. Reads the drives for
; `list_tag` as well. Clobbers AX/BX/CX/SI/DI.
all_images:
    call read_drives
    jc .done
    mov di, images
    mov word [count], 0
    xor bx, bx
    call .kind
    jc .done
    mov ax, [count]
    mov [floppies], ax
    mov bx, 1
    call .kind
    jc .done
    mov ah, IMAGES_NONE
    cmp word [count], 1              ; CF=1 if there are none
.done:
    ret
.kind:
    call read_page
    jc .last
    mov al, [catalog]
    xor ah, ah
    mov cx, LIST_MAX
    sub cx, [count]
    cmp ax, cx
    jbe .copy
    mov ax, cx
.copy:
    add [count], ax
    mov cx, NAME_SIZE
    mul cx
    mov cx, ax
    mov si, catalog + 1
    rep movsb
    add bx, IMAGES_PAGE
    cmp word [count], LIST_MAX
    jae .end
    cmp byte [catalog], IMAGES_PAGE  ; a page with room is the last one
    jae .kind
.end:
    clc
    ret
.last:
    cmp ah, IMAGES_NONE
    je .end
    stc
    ret

; BX=index -> SI=name in `images`. Clobbers AX/DX.
image_at:
    mov ax, NAME_SIZE
    mul bx
    add ax, images
    mov si, ax
    ret

; `name` -> BX=index in `images`, CF=1 if absent. Clobbers AX/SI/DI.
find_image:
    xor bx, bx
    mov si, images
    mov di, name
.next:
    cmp bx, [count]
    cmc
    jc .done
    call same_name
    je .done
    inc bx
    add si, NAME_SIZE
    jmp short .next
.done:
    ret

; Put the floppy with the name at DI into `drive`. BX=page to start with, as in
; `read_page`. CF=1 and AH=status on failure. Clobbers AX/BX/CX/SI/DI.
mount_image:
    call read_page
    jc .failed
    mov cl, [catalog]
    xor ch, ch
    mov si, catalog + 1
.next:
    call same_name
    je .found
    add si, NAME_SIZE
    loop .next
    add bx, IMAGES_PAGE
    cmp bx, LIST_MAX
    jb mount_image
.absent:
    mov ah, IMAGES_LOST
    stc
    ret
.found:
    mov bl, [catalog]
    sub bl, cl
    or bl, BIOS_SMART_SELECT
    jmp drive_action
.failed:
    cmp ah, IMAGES_NONE
    je .absent
    stc
    ret

; SI=name, DX=its index in the list -> DI=drive that holds it, the kind of a
; hard disk or 0. BX=record of the drive. Clobbers AX.
list_tag:
    call image_drive
    jc .none
    mov ah, tag_b - tag_a
    mul ah
    add ax, tag_a
    mov di, ax
    ret
.none:
    xor di, di
    cmp dx, [floppies]
    jb .done
    mov di, tag_hard_disk
.done:
    ret

; SI=name -> AL=drive that holds the image, BX=its record. CF=1 if none does.
image_drive:
    push di
    mov bx, drives
    xor ax, ax
.next:
    push ax
    lea di, [bx+1]                   ; no name in an empty drive
    call same_name
    pop ax
    je .done                         ; CF=0
    inc ax
    add bx, DRIVE_SIZE
    cmp al, DRIVES
    jb .next
    stc
.done:
    pop di
    ret

; SI=name -> `source`, the image to change. Clobbers CX/DI/SI.
take_source:
    mov di, source
    mov cx, NAME_SIZE
    rep movsb
    ret

; CF=1 if a drive holds `source`, SI=what happened, DI=what to do. Clobbers AX/BX.
source_held:
    mov si, source
    call image_drive
    cmc
    jnc .done
    mov si, err_used
    cmp al, DRIVE_C
    mov di, fix_eject
    jne .held
    mov di, fix_setup                ; only BIOS Setup changes C
.held:
    stc
.done:
    ret

; AL=action for `source`. Rename gives it the name in `name`. CF=1 on failure,
; SI=what happened, DI=what to do or 0. Clobbers AX/BX/CX.
change_image:
    mov di, command
    stosb
    add di, 5                        ; no level and size
    mov si, source
    mov cx, NAME_SIZE
    rep movsb
    cmp al, RENAME_IMAGE
    jne .send
    mov si, name
    mov cl, NAME_SIZE
    rep movsb
.send:
    call image_request
    jnc .done
    call new_error
    call name_error
    stc
.done:
    ret

; DEL name.IMG
cmd_del:
    call source_word
    call no_more
    call source_check
    mov si, ask_delete
    call puts
    mov si, source
    call puts
    mov si, ask_files
    call confirm
    mov si, deleting
    call puts_line
    mov al, DELETE_IMAGE
    call change_image
    mov dx, deleted
; CF=1 with SI and DI of a failure, otherwise DX=text.
changed:
    jnc .done
    cmp si, err_image
    jne fail_advice
    mov si, not_found
    jmp fail
.done:
    mov si, dx
    call puts_line
    jmp done

; REN old.IMG new.IMG
cmd_ren:
    call source_word
    call name_word
    jc bad_usage
    call no_more
    call source_check
    mov al, RENAME_IMAGE
    call change_image
    mov dx, renamed
    jmp short changed

; The next word -> `source`.
source_word:
    call name_word
    jc bad_usage
    push si
    mov si, name
    call take_source
    pop si
    ret

source_check:
    call read_drives
    jc smart_fail
    call source_held
    jc fail_advice
    ret

ask_delete: db 'Delete ',0
ask_files:  db ' and all files in it (Y/N)? ',0
deleting:   db 'Deleting...',0
deleted:    db 'Image deleted.',0
renamed:    db 'Image renamed.',0
fix_eject:  db 'Eject it first',0
fix_setup:  db 'Eject it in Setup',0

section .bss
catalog:  resb 1 + IMAGES_PAGE * NAME_SIZE ; a page of the list
count:    resw 1                         ; names in `images`
floppies: resw 1                         ; the hard disks follow them
source:   resb NAME_SIZE
section .text
