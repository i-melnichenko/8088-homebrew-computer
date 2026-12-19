; BIOS monitor. The catalog shares the sector scratch buffer until
; an image is opened. Do not start a slow SD operation inside an EVENT ACK.
boot_key:
    mov ah, [es:MENU_PAGE]
    cmp ah, PAGE_SD_BUSY
    je .none
    cmp al, KEY_BACK
    je .back
    cmp ah, PAGE_BOOT
    je .source
    cmp ah, PAGE_IMAGES
    jne .none
    cmp al, KEY_ENTER
    je .open
    cmp al, KEY_UP
    jne .next
    cmp byte [es:SD_ITEM], 0
    je .none
    dec byte [es:SD_ITEM]
    jmp .dirty
.next:
    mov al, [es:SD_ITEM]
    inc al
    cmp al, [es:SD_COUNT]
    jae .none
    mov [es:SD_ITEM], al
    jmp .dirty
.back:
    cmp ah, PAGE_BOOT
    je .root
    mov byte [es:MENU_PAGE], PAGE_BOOT
    jmp .dirty
.root:
    mov byte [es:MENU_PAGE], PAGE_MENU
    jmp .dirty
.source:
    cmp al, KEY_ENTER
    je .choose
    xor byte [es:BOOT_ITEM], 1
    jmp .dirty
.choose:
    test byte [es:RAM_BANK_MASK], 1
    jz .requirements
    RUNTIME_ENTER
    test byte [es:RT_FLAGS], RT_TIMER
    RUNTIME_LEAVE
    jz .requirements
    cmp byte [es:BOOT_ITEM], 0
    jne .list
    cmp byte [es:API_HOST_MODE], 2
    jne .missing
    RUNTIME_ENTER
    cmp byte [es:PC_MOUNTED], 1
    RUNTIME_LEAVE
    jne .missing
    mov al, 1
    ret
.missing:
    mov byte [es:MENU_PAGE], PAGE_NO_BOOT
    jmp short .dirty
.requirements:
    mov byte [es:SD_STATUS], 7
    mov byte [es:MENU_PAGE], PAGE_SD_ERROR
    jmp short .dirty
.list:
    mov byte [es:SD_ITEM], 0
    mov al, SD_LIST
    jmp short .queue
.open:
    ; The mount overwrites the catalog with sector zero.
    mov bl, [es:SD_ITEM]
    mov di, SD_FILENAME
    call sd_copy_name
    mov byte [es:di], 0
    mov al, SD_MOUNT_RW
.queue:
    mov [es:SD_JOB], al
    mov byte [es:MENU_PAGE], PAGE_SD_BUSY
.dirty:
    mov byte [es:MENU_DIRTY], 1
.none:
    xor al, al
    ret

; Called from monitor_loop after the loading message has reached the LCD.
; AL=1 jumps to pc_boot with a verified sector zero, independent of UART.
boot_step:
    cmp byte [es:MENU_PAGE], PAGE_SD_BUSY
    jne .idle
    cmp byte [es:MENU_DIRTY], 0
    jne .idle
    cmp byte [es:UI_PENDING], 0
    jne .idle
    cmp byte [es:SCREEN_POSITION], 80
    jb .idle
    mov al, [es:SD_JOB]
    xor bx, bx
    mov bl, [es:SD_ITEM]
    RUNTIME_ENTER
    push bx
    call sd_request
    pop bx
    jnc .requested
    cmp byte [es:SD_OPERATION], SD_MOUNT_RW
    jne .failed
    cmp al, SD_INVALID              ; old firmware only supports mount 02h
    je .readonly
    cmp al, SD_PROTECTED
    jne .failed
.readonly:
    mov al, SD_MOUNT
    call sd_request
    jmp short .requested
.failed:
    stc
.requested:
    RUNTIME_LEAVE
    mov byte [es:SMART_PHASE], SMART_IDLE
    mov byte [es:SMART_SETTLE], 0
    mov byte [es:MENU_DIRTY], 1
    jc .error
    cmp byte [es:SD_JOB], SD_LIST
    je .catalog
    RUNTIME_ENTER
    cmp word [es:PC_SECTOR + 510], 0AA55h
    jne .invalid
    mov byte [es:PC_SD], 1
    mov byte [es:PC_SD_BOOT], 1
    mov byte [es:PC_WRITABLE], 0
    cmp byte [es:SD_OPERATION], SD_MOUNT_RW
    jne .mounted
    mov byte [es:PC_WRITABLE], 1
.mounted:
    mov byte [es:PC_MOUNTED], 1
    mov byte [es:PC_CACHE_VALID], 0
    RUNTIME_LEAVE
    mov al, 1
    ret
.invalid:
    RUNTIME_LEAVE
    mov al, 4
    jmp short .error
.catalog:
    RUNTIME_ENTER
    mov al, [es:PC_SECTOR]
    RUNTIME_LEAVE
    test al, al
    jz .error
    cmp al, SD_MAX
    ja .protocol
    mov [es:SD_COUNT], al
    mov byte [es:MENU_PAGE], PAGE_IMAGES
.idle:
    xor al, al
    ret
.protocol:
    xor al, al
.error:
    cmp al, 6
    ja .protocol
    mov [es:SD_STATUS], al
    mov byte [es:MENU_PAGE], PAGE_SD_ERROR
    xor al, al
    ret

; ES:DI = first body row. Render at most three names, with scroll rail.
boot_render:
    cmp al, PAGE_IMAGES
    je .images
    cmp al, PAGE_SD_BUSY
    je .busy
    cmp al, PAGE_SD_ERROR
    je .error
    mov si, boot_uart
    call menu_line
    mov si, boot_sd
    call menu_line
    mov bx, SCREEN_BUFFER + 20
    cmp byte [es:BOOT_ITEM], 0
    je .mark
    add bx, 20
.mark:
    mov byte [es:bx], '>'
    mov si, back_hint
    jmp menu_line
.busy:
    mov si, sd_wait
    call menu_line
    mov al, ' '
    mov cx, 40
    rep stosb
    ret
.error:
    xor bx, bx
    mov bl, [es:SD_STATUS]
    shl bx, 1
    mov si, [sd_errors + bx]
    call menu_line
    mov si, sd_hint
    cmp byte [es:SD_STATUS], 3
    je .hint
    mov si, sd_blank
.hint:
    call menu_line
    mov si, back_hint
    jmp menu_line
.images:
    xor bx, bx
    mov bl, [es:SD_ITEM]
    sub bx, 2
    jnc .start
    xor bx, bx
.start:
    push bx
    mov dx, 3
.row:
    push di
    mov al, ' '
    mov cx, 20
    rep stosb
    pop di
    cmp bl, [es:SD_COUNT]
    jae .blank
    cmp bl, [es:SD_ITEM]
    jne .name
    mov byte [es:di], '>'
.name:
    push di
    add di, 2
    call sd_copy_name
    pop di
.blank:
    add di, 20
    inc bx
    dec dx
    jnz .row
    pop ax
    mov bl, [es:SD_COUNT]
    xor bh, bh
    jmp menu_scroll_rail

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

boot_uart: db '  UART disk',0
boot_sd: db '  microSD images',0
sd_title: db 'MICROSD IMAGES',0
sd_wait: db 'Reading microSD...',0
sd_errors: dw sd_link, sd_none, sd_fat, sd_empty, sd_image, sd_io, sd_link, sd_require
sd_link: db 'Smart IO unavailable',0
sd_none: db 'SD card not ready',0
sd_fat: db 'Cannot mount FAT',0
sd_empty: db 'No 1.44 MB images',0
sd_hint: db 'Put .IMG in FAT root',0
sd_image: db 'Invalid boot image',0
sd_io: db 'SD read failed',0
sd_require: db 'Need RAM0 and timer',0
sd_blank: db 0
