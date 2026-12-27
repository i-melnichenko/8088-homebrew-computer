; Never access the card from a keyboard EVENT acknowledgement. The monitor
; queues one job and lets the display finish before taking the mailbox.
JOB_DRIVES equ 0                   ; read the drives for the main menu
JOB_DRIVE  equ 1                   ; read them again and open one
JOB_BOOT   equ 2
JOB_LIST   equ 3
; Higher job codes are the low byte of a Configure argument.
JOB_SELECT equ 10h                 ; plus catalog index
JOB_RO     equ 20h
JOB_RW     equ 30h
JOB_EJECT  equ 40h
ERR_EMPTY  equ 12
ERR_BOOT   equ 13
ERR_SYSTEM equ 14

; SD_KNOWN counts failed JOB_DRIVES requests. A lost link gets one retry,
; a module that keeps refusing cannot hold up the menu.
SD_TRIES   equ 2
SD_VALID   equ 3

; The display came (AL=1) or went (AL=0). A new session may belong to a
; restarted module with another card. Failures stay counted, because each of
; them also restarts the session.
drives_session:
    cmp byte [es:MENU_PAGE], PAGE_SD_BUSY
    jne .known
    cmp byte [es:SD_JOB], JOB_DRIVES
    jne .done
    mov byte [es:MENU_PAGE], PAGE_MENU ; menu_render decides again
    ret
.known:
    ja .done                         ; the error and drive pages keep their view
    test al, al
    jz .done
    cmp byte [es:MENU_PAGE], PAGE_IMAGES
    je .done
    cmp byte [es:SD_KNOWN], SD_VALID
    jne .done
    mov byte [es:SD_KNOWN], 0
.done:
    ret

drive_open:
    mov byte [es:DRIVE_ITEM], 0
    mov al, JOB_DRIVE
    jmp boot_queue

boot_disk:
    mov byte [es:SD_JOB], JOB_BOOT
    mov al, ERR_SYSTEM
    test byte [ss:RT_FLAGS], RT_TIMER
    jz boot_error
    mov al, JOB_BOOT
boot_queue:
    mov [es:SD_JOB], al
    mov al, PAGE_SD_BUSY
boot_page:
    mov byte [es:UI_CHOICE], 0       ; every confirmation opens on Cancel
    mov [es:MENU_PAGE], al
boot_dirty:
    mov byte [es:MENU_DIRTY], 1
boot_idle:
    xor al, al
    ret

; SS is the working bank throughout the monitor (before PC relocation).
; Return the selected slot's mode in AL and its record offset in BX.
; Clobbers AH.
drive_status:
    mov al, SD_RECORD
    mul byte [es:SD_DRIVE]
    add ax, SD_DRIVES
    mov bx, ax
    mov al, [ss:bx]
    ret

; AH=page. ZF=1 only after the video driver has sent the whole prompt.
; A repeated Enter must not dismiss an LCD error or confirm an unseen action.
dialog_ready:
    cmp byte [es:VIDEO_ACTIVE], 1
    jne .done
    cmp ah, [es:UI_PAGE]
    jne .done
    cmp byte [es:MENU_DIRTY], 0
    jne .done
    cmp byte [es:UI_PENDING], 0
.done:
    ret

; Two choices with Cancel first. AL=KEY_*, AH=page. CF=1 to leave without
; acting. Otherwise ZF=1 only when the action is selected and visible.
; Clobbers AL/BL.
confirm_key:
    cmp al, KEY_BACK
    je .cancel
    cmp al, KEY_ENTER
    jne .move
    cmp byte [es:UI_CHOICE], 0
    je .cancel
    call dialog_ready
    clc
    ret
.move:
    mov bl, al
    sub bl, KEY_UP                   ; Up=0, Down=1
    cmp bl, [es:UI_CHOICE]
    je .stay
    mov [es:UI_CHOICE], bl
    mov byte [es:MENU_DIRTY], 1
.stay:
    or al, al                        ; CF=0, ZF=0
    ret
.cancel:
    stc
    ret

boot_key:
    cmp ah, PAGE_SD_BUSY
    je boot_idle
    cmp ah, PAGE_SD_ERROR
    jne .choices
    ; The error only replaces the help of the main menu. Any key returns to
    ; that menu, but a repeated Enter must not retry before it is visible.
    cmp al, KEY_ENTER
    jne .dismiss
    call dialog_ready
    jne boot_idle
.dismiss:
    push ax
    mov al, PAGE_MENU
    call boot_page
    pop ax
    cmp al, KEY_BACK
    je boot_idle
    jmp menu_key
.choices:
    cmp al, KEY_BACK
    je .back
    cmp ah, PAGE_IMAGES
    je .images
    cmp al, KEY_ENTER
    je .action
    mov bx, DRIVE_ITEM
    mov cl, 3
    jmp short .move
.back:
    mov al, PAGE_MENU
    cmp ah, PAGE_DRIVE
    je boot_page
    mov al, PAGE_DRIVE
    jmp boot_page
.images:
    cmp al, KEY_ENTER
    je .select
    mov bx, SD_ITEM
    mov cl, [es:SD_COUNT]
.move:
    cmp al, KEY_UP
    jne .next
    cmp byte [es:bx], 0
    je boot_idle
    dec byte [es:bx]
    jmp boot_dirty
.next:
    mov al, [es:bx]
    inc al
    cmp al, cl
    jae boot_idle
    mov [es:bx], al
    jmp boot_dirty
.select:
    mov al, [es:SD_ITEM]
    or al, JOB_SELECT
    jmp boot_queue
.action:
    mov al, JOB_LIST
    cmp byte [es:DRIVE_ITEM], 0
    je boot_queue
    mov al, JOB_EJECT
    cmp byte [es:DRIVE_ITEM], 2
    je boot_queue
    call drive_status
    cmp al, SD_RO
    je .enable
    cmp al, SD_RW
    jne .empty
    mov al, JOB_RO
    jmp boot_queue
.enable:
    mov al, JOB_RW
    jmp boot_queue
.empty:
    mov al, ERR_EMPTY
boot_error:
    cmp al, ERR_SYSTEM
    jbe .known
    xor al, al
.known:
    mov [es:SD_STATUS], al
    cmp byte [es:SD_JOB], JOB_DRIVES
    je .menu
    mov byte [es:SD_KNOWN], 0        ; the card may be gone, read it again later
    mov al, PAGE_SD_ERROR
    jmp boot_page
.menu:
    inc byte [es:SD_KNOWN]           ; the menu shows the error in their place
    mov al, PAGE_MENU
    jmp boot_page

; AL=operation, BX=argument. Keep the validated reply in PC_SECTOR.
boot_request:
    RUNTIME_ENTER
    call sd_exchange
    RUNTIME_LEAVE
    ret

boot_step:
    cmp byte [es:MENU_PAGE], PAGE_SD_BUSY
    jne boot_idle
    cmp byte [es:MENU_DIRTY], 0
    jne boot_idle
    cmp byte [es:UI_PENDING], 0
    jne boot_idle
    xor bx, bx
    mov al, [es:SD_JOB]
    cmp al, JOB_LIST
    je .list
    jb .query
    mov bl, al
    mov bh, [es:SD_DRIVE]
.query:
    push bx
    mov al, SD_CONFIG
    call boot_request
    pop bx
    jc boot_error
    cmp bh, SD_DRIVE_C
    mov bx, 0
    je .query                        ; the reply about C has other records
    ; A query also restores the NVS selections on a fresh ESP32, without
    ; scanning the catalog.
    RUNTIME_ENTER
    call sd_publish
    mov al, 0                        ; malformed A/B records have no module status
    jc .published
    call hd_query
.published:
    RUNTIME_LEAVE
    jc boot_error
    mov byte [es:SD_KNOWN], SD_VALID
    mov al, PAGE_MENU
    cmp byte [es:SD_JOB], JOB_DRIVES
    je boot_page
    cmp byte [es:SD_JOB], JOB_BOOT
    je .boot
    mov al, PAGE_DRIVE
    jmp boot_page
.list:
    mov bl, [es:SD_DRIVE]
    shr bl, 1                        ; 1=hard disks, for C
    mov al, SD_LIST
    call boot_request
    jc boot_error
    mov al, [ss:PC_SECTOR]
    test al, al
    jz .protocol
    cmp al, SD_MAX
    ja .protocol
    mov [es:SD_COUNT], al
    mov byte [es:SD_ITEM], 0
    mov al, PAGE_IMAGES
    jmp boot_page
.protocol:
    xor al, al
    jmp boot_error
.boot:
    xor bx, bx
    cmp byte [ss:SD_DRIVES], SD_MISSING
    je .missing
    cmp byte [ss:SD_DRIVES], 0
    jne .first
    mov al, ERR_EMPTY
    cmp byte [ss:HD_MODE], 0
    je boot_error
    mov byte [es:MENU_SELECTED], SD_DRIVE_C
    mov byte [es:SD_DRIVE], SD_DRIVE_C
    cmp byte [ss:HD_MODE], SD_MISSING
    jae .missing
    mov word [ss:SD_HIGH], SD_C_TAG
.first:
    ; The catalog or a B operation may have overwritten the sector buffer.
    ; Always fetch the first sector and check its signature before moving BIOS state.
    mov al, SD_PACKED
    call boot_request
    mov word [ss:SD_HIGH], 0         ; keeps CF
    jc boot_error
    mov al, ERR_BOOT
    cmp word [ss:PC_SECTOR + 510], 0AA55h
    jne boot_error
    mov byte [ss:PC_SD], 1
    mov byte [ss:PC_SD_BOOT], 1
    mov byte [ss:PC_MOUNTED], 1
    mov byte [ss:PC_CACHE_VALID], 0
    mov al, 1
    ret
.missing:
    mov al, 4
    jmp boot_error

boot_status_title:
    mov si, boot_title
    cmp byte [es:SD_JOB], JOB_BOOT
    je .done
    mov si, sd_title
.done:
    ret

; Shared by video and the optional LCD. AL=page, BL=body row (1..3).
boot_status_line:
    cmp al, PAGE_SD_BUSY
    je .busy
    cmp bl, 1
    jne .hint
    xor bx, bx
    mov bl, [es:SD_STATUS]
    shl bx, 1
    mov si, [sd_errors + bx]
    jmp menu_line
.hint:
    cmp bl, 2
    jne .blank
    call boot_status_hint
    jmp menu_line
.busy:
    cmp bl, 1
    jne .blank
    mov si, sd_wait
    cmp byte [es:SD_JOB], JOB_BOOT
    jne .line
    mov si, sd_loading
    jmp short .line
.blank:
    mov si, sd_blank
.line:
    jmp menu_line

; -> SI=what to do about SD_STATUS, or sd_blank. Preserves the rest.
boot_status_hint:
    mov si, sd_hint
    cmp byte [es:SD_STATUS], 3
    je .done
    mov si, sd_eject_hint
    cmp byte [es:SD_STATUS], 10
    je .done
    cmp byte [es:SD_JOB], JOB_BOOT
    jne .blank
    mov si, sd_boot_hint
    cmp byte [es:SD_STATUS], ERR_EMPTY
    je .done
    cmp byte [es:SD_STATUS], ERR_BOOT
    je .done
    cmp byte [es:SD_STATUS], 4
    je .done
.blank:
    mov si, sd_blank
.done:
    ret

; BL=index, ES:DI=destination. At most 16 printable ASCII bytes.
; Advances DI, clobbers AX/CX/SI. Catalog lives in the working bank.
sd_copy_name:
    push ds
    LOAD_BANK ax
    mov ds, ax
    mov ax, SD_NAME
    mul bl
    mov si, ax
    add si, PC_SECTOR + 1
    mov cx, SD_NAME - 1
.letter:
    lodsb
    cmp al, 32
    jb .end
    cmp al, 126
    ja .end
    stosb
    loop .letter
.end:
    pop ds
    ret

; Shared with the 18-cell pane of the monitor, so keep them that short.
sd_title: db 'DRIVES',0
sd_wait: db 'Accessing microSD...',0
sd_loading: db 'Booting disk...',0
sd_errors: dw sd_link, sd_none, sd_fat, sd_empty, sd_image, sd_io, sd_update, sd_locked
           dw sd_io, sd_link, sd_in_use, sd_save, sd_no_disk, sd_invalid_boot, sd_require
sd_link: db 'Smart IO not ready',0
sd_none: db 'SD card not ready',0
sd_fat: db 'Cannot mount FAT',0
sd_empty: db 'No images',0
sd_hint: db 'Put .IMG in root',0
sd_image: db 'Image unavailable',0
sd_io: db 'SD transfer failed',0
sd_update: db 'Update Smart IO',0
sd_locked: db 'Image is read only',0
sd_in_use: db 'Image is in use',0
sd_eject_hint: db 'Eject other drive',0
sd_save: db 'Settings error',0
sd_no_disk: db 'No disk inserted',0
sd_invalid_boot: db 'Invalid boot image',0
sd_boot_hint: db 'Select boot image',0
sd_require: db 'Need IRQ0 timer',0
sd_blank: db 0
