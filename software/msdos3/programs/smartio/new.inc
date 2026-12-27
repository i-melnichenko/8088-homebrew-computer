; New images. The module builds the file in levels, so that every request is
; short and the progress is known: 0 removes the file, NEW_FULL is the full
; size and NEW_DONE gives it its name.
NEW_IMAGE    equ 7                       ; action, as NET_*
NEW_FULL     equ 32
NEW_DONE     equ NEW_FULL + 1
NEW_TAKEN    equ 10                      ; statuses, the next three in new_errors
NEW_MORE     equ 15                      ; send the same level again
NEW_NAME_MAX equ NAME_SIZE - 1 - 4       ; without .IMG
FLOPPY_MAX   equ 1440                    ; KB
HARD_DISK_MAX equ 256                    ; MB, less than any floppy has KB

; Create `name` with `new_size` KB. [new_show]=routine that shows `new_level`
; and returns CF=1 to stop. CF=1 on failure, SI=what happened, DI=what to do or 0.
new_create:
    mov byte [new_level], 0
    call new_drive
    cmp byte [drive], DRIVE_C
    jne .up
    mov bx, 1
    call read_page
    jc .no_list
    cmp byte [catalog], IMAGES_PAGE  ; BIOS Setup shows only one page
    jb .up
    mov si, err_many
    mov di, fix_many
    stc
    ret
.no_list:
    cmp ah, IMAGES_NONE
    jne .failed
.up:
    call [new_show]
    jc .stopped
    inc byte [new_level]
    call new_send
    jc .failed
    cmp byte [new_level], NEW_DONE
    jb .up
    ret                              ; CF clear
.stopped:
    mov si, new_stopped
    xor di, di
    jmp short .remove
.failed:
    call new_error
.remove:
    push si
    push di
.down:
    cmp byte [new_level], 0
    je .gone
    dec byte [new_level]
    call [new_show]
    call new_send
    jnc .down                        ; the module removes the rest with the next image
.gone:
    pop di
    pop si
    stc
    ret

; Take the file to `new_level`. CF=1 and AH=status on failure.
; Clobbers AX/CX/SI/DI.
new_send:
    mov di, command
    mov al, NEW_IMAGE
    stosb
    mov si, new_level                ; the size and the name follow
    mov cx, 1 + 4 + NAME_SIZE
    rep movsb
; Repeat `command` until the module has finished it. CF=1 and AH=status on failure.
image_request:
    mov di, command
    mov al, BIOS_SMART_NET_COMMAND
    call request
    jnc .done
    cmp ah, NEW_MORE
    je image_request
    stc
.done:
    jmp wipe_command                 ; other actions carry no data

; CF=1 if `new_size` is a floppy.
new_floppy:
    cmp word [new_size+2], 1
    jnc .done
    cmp word [new_size], FLOPPY_MAX + 1
.done:
    ret

; Set `drive` to the one that takes the new image: B or C.
new_drive:
    mov byte [drive], DRIVE_C
    call new_floppy
    jnc .done
    mov byte [drive], 1
.done:
    ret

; AH=status -> SI=what happened, DI=what to do or 0. Clobbers BX.
new_error:
    mov bl, ah
    sub bl, NEW_TAKEN
    cmp bl, (new_errors.end - new_errors) / 4
    jae smart_error
    xor bh, bh
    shl bx, 1
    shl bx, 1
    mov si, [new_errors+bx]
    mov di, [new_errors+bx+2]
    ret

; Every size here is valid, so a rejected request means the name.
name_error:
    cmp si, err_command
    jne .done
    mov si, err_name
    mov di, fix_name
.done:
    ret

; The next word -> `name` with .IMG. CF=1 if it is missing or too long.
; Clobbers AX/BX/CX/DI.
name_word:
    call next_word
    jc .done
    call new_clear
    push si
    mov si, word_text
    call length
    mov di, name
    rep movsb
    call new_extension
    pop si
.done:
    ret

; Clobbers AX/CX/DI.
new_clear:
    mov di, name
    mov cx, WORD_MAX + 1
    xor al, al
    rep stosb
    ret

; Append .IMG to `name` if it is missing. CF=1 if the name is too long.
; Clobbers BX/CX/SI.
new_extension:
    mov si, name
    call length
    mov bx, si
    add bx, cx
    cmp cx, 5
    jb .append
    cmp word [bx-4], '.I'
    jne .append
    cmp word [bx-2], 'MG'
    jne .append
    cmp cx, NAME_SIZE
    cmc
    ret
.append:
    cmp cx, NEW_NAME_MAX + 1
    cmc
    jc .done
    mov word [bx], '.I'
    mov word [bx+2], 'MG'
.done:
    ret

; `new_level` -> SI=four characters. Clobbers AX/CL.
new_percent:
    mov al, [new_level]
    mov ah, 25                       ; 100 / NEW_FULL = 25 / 8
    mul ah
    mov cl, 3
    shr ax, cl
    mov si, percent
    mov word [si], '  '
    aam
    add al, '0'
    mov [si+2], al
    mov al, ah
    test al, al
    jz .done
    aam
    add al, '0'
    mov [si+1], al
    test ah, ah
    jz .done
    add ah, '0'
    mov [si], ah
.done:
    ret

; NEW name.IMG 360 | 720 | 1440, NEW name.IMG megabytes
cmd_new:
    call name_word
    jc .bad
    call next_word
    jc .bad
    call number
    jc .bad
    push ax
    call no_more
    pop ax
    cmp ax, FLOPPY_MAX
    ja .bad
    mov cx, 1
    cmp ax, HARD_DISK_MAX
    ja .size
    mov cx, 1024
.size:
    mul cx
    mov [new_size], ax
    mov [new_size+2], dx
    mov byte [stopped], 0
    mov ax, 2523h                    ; DOS restores it on exit
    mov dx, .break
    int 21h
    mov word [new_show], .show
    call new_create
    pushf
    call newline
    popf
    jc .failed
    cmp byte [drive], DRIVE_C
    jne .floppy
    mov si, new_hard_ready
    call puts_line
    jmp done
.floppy:
    mov si, new_ready
    call puts
    mov dl, [drive]
    add dl, 'A'
    call putc
    mov si, space
    call puts
    mov si, name
    call puts_line
    jmp done
.failed:
    cmp si, err_command              ; no such size, or no valid name
    jne fail_advice
.bad:
    jmp bad_usage
.show:
    mov si, new_creating
    call puts
    mov si, name
    call puts
    mov si, colon
    call puts
    call new_percent
    call puts
    mov ah, 0Bh                      ; DOS looks for Ctrl+C
    int 21h
    cmp byte [stopped], 1
    cmc
    ret
.break:
    mov byte [cs:stopped], 1
    iret

; `word_text` -> AX, CF=1 if it is not a number. Clobbers BX/DX.
number:
    push si
    mov si, word_text
    xor bx, bx
.next:
    lodsb
    sub al, '0'
    cmp al, 10
    jae .end
    cbw
    xchg ax, bx
    mov dx, 10
    mul dx
    jc .done
    add bx, ax
    jnc .next
    jmp short .done
.end:
    mov al, [si-1]
    neg al                           ; CF=1 unless this is the end
    mov ax, bx
.done:
    pop si
    ret

new_errors:
    dw err_taken, fix_taken, err_full, fix_full, err_pieces, fix_pieces
    dw err_used, fix_eject
.end:
err_taken:      db 'Name is taken',0
fix_taken:      db 'Use another name',0
err_full:       db 'Card is full',0
fix_full:       db 'Delete some images',0
err_pieces:     db 'Card fragmented',0
fix_pieces:     db 'Use an empty card',0
err_many:       db 'Too many images',0
fix_many:       db 'Delete one of 16',0
err_name:       db 'Invalid name',0
fix_name:       db 'Use A-Z and 0-9',0
new_stopped:    db 'Cancelled',0
new_creating:   db 13,'Creating ',0
new_hard_ready: db 'Hard disk created. '
new_hard_hint:  db 'Select it in BIOS Setup under Drive C.',0
new_ready:      db 'Ready. To use it enter SMARTIO ',0
percent:        db '  0%',0

section .bss
new_show:  resw 1
stopped:   resb 1
new_level: resb 1                        ; these three in the order of the request
new_size:  resw 2
name:      resb WORD_MAX + 1
section .text
