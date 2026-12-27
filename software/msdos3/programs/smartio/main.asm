; SMARTIO.COM for MS-DOS 3: drives, new images, Wi-Fi, UTC clock and updates of the Smart IO
; module while DOS is running. No arguments open the menu, usage is below.
; Every request goes through INT 60h, port C0h belongs to the BIOS.
BITS 16
CPU 8086
ORG 100h
%include "bios_api.inc"

start:
    cld
    mov ah, 30h
    int 21h
    mov si, need_dos
    cmp al, 3
    jne fail
    xor ax, ax
    xor bx, bx
    int BIOS_INT_BOARD
    mov si, need_bios
    cmp bx, BIOS_API_SIGNATURE
    jne fail
    test dx, BIOS_API_FEATURE_SMART_IO
    jz fail
    call wipe_command                ; DOS does not clear the memory of a COM
    mov si, 81h
    call next_word
    jc menu
    mov bx, commands
    call dispatch
bad_usage:
    mov si, usage
    call puts
    mov al, 1
    jmp short exit

; AH=module status.
smart_fail:
    call smart_error
; SI=message, DI=advice or 0.
fail_advice:
    test di, di
    jz fail
    call puts_line
    mov si, di
; SI=message.
fail:
    call puts_line
    mov al, 1
    jmp short exit
done:
    xor al, al
exit:
    mov ah, 4Ch
    int 21h

cmd_help:
    mov si, usage
    call puts
    jmp short done

; Command line.

; SI=text -> SI past the next word, uppercase ASCIZ copy in `word`, CF=1 at
; the end. A slash starts a new word. Clobbers AX/CX/DI.
next_word:
    lodsb
    cmp al, ' '
    je next_word
    cmp al, 9
    je next_word
    dec si
    cmp al, 13
    je .end
    mov di, word_text
    mov cx, WORD_MAX
.next:
    lodsb
    cmp al, ' '
    jbe .done
    cmp al, '/'
    jne .keep
    cmp di, word_text
    jne .done
.keep:
    call upcase
    jcxz .next                       ; one more than any valid word can have
    stosb
    dec cx
    jmp short .next
.done:
    dec si
    mov byte [di], 0
    clc
    ret
.end:
    stc
    ret

upcase:
    cmp al, 'a'
    jb .done
    cmp al, 'z'
    ja .done
    sub al, 'a' - 'A'
.done:
    ret

; Only whitespace may follow.
no_more:
    call next_word
    jnc bad_usage
    ret

; BX=pairs of name and handler. Jump to the handler of `word_text` or return.
dispatch:
    mov di, [bx]
    test di, di
    jz .none
    push si
    mov si, word_text
.char:
    lodsb
    cmp al, [di]
    jne .other
    inc di
    test al, al
    jnz .char
    pop si
    pop ax                           ; return address
    jmp [bx+2]
.other:
    pop si
    add bx, 4
    jmp short dispatch
.none:
    ret

cmd_status:
    call no_more
    call read_drives
    jc smart_fail
    mov byte [drive], 0
.next:
    call print_drive
    inc byte [drive]
    cmp byte [drive], DRIVES
    jb .next
    call read_net
    jc smart_fail
    call print_net
    jmp done

; DOS caches its date. Set it and the time through DOS from a single
; snapshot, even if the module synchronized after IO.SYS started.
cmd_time:
    call no_more
    mov di, clock
    mov al, BIOS_SMART_CLOCK
    call request
    jc smart_fail
    mov si, clock + 4
    call .pair
    mov al, 100
    mul dh
    xor dh, dh
    add ax, dx
    mov cx, ax                       ; full binary year
    call .pair                       ; DH=month, DL=day
    mov ah, 2Bh
    int 21h
    or al, al
    jnz .invalid
    mov si, clock
    call .pair
    mov cx, dx                       ; CH=hour, CL=minute
    call .pair                       ; DH=second, DL=0 hundredths
    mov ah, 2Dh
    int 21h
    or al, al
    jnz .invalid
    mov si, clock_set
    call puts_line
    jmp done
.invalid:
    mov si, clock_error
    jmp fail
.pair:                               ; two packed BCD bytes at DS:SI -> DH, DL
    call .binary
    mov dh, al
    call .binary
    mov dl, al
    ret
.binary:
    lodsb
    mov ah, al
    and al, 0Fh
    shr ah, 1
    shr ah, 1
    shr ah, 1
    shr ah, 1
    aad
    ret

cmd_list:
    call no_more
    call read_drives
    jc smart_fail
    xor bx, bx
    call .list
    push ax
    mov bx, 1
    call .list
    pop bx
    and ah, bh                       ; a status if both are empty
    jnz smart_fail
    jmp done
.list:                               ; BX=kind -> AH=0, or IMAGES_NONE
    call read_images
    jnc .print
    cmp ah, IMAGES_NONE
    jne smart_fail
    ret
.print:
    mov si, images + 1
    mov cl, [images]
.next:
    push cx
    call image_tag                   ; DI=tag or 0
    mov dx, NAME_SIZE + 1
    call puts_field
    push si
    mov si, di
    test di, di
    jnz .tag
    test bl, bl
    jz .line
    mov si, tag_hard_disk
.tag:
    call puts
.line:
    call newline
    pop si
    add si, NAME_SIZE
    pop cx
    dec cl
    jnz .next
    xor ah, ah
    ret

; The same for A: B, B name.img [/R | /W], B /R, B /W, B /E
cmd_a:
    mov byte [drive], 0
    jmp short cmd_drive
cmd_b:
    mov byte [drive], 1
cmd_drive:
    call next_word
    jc .show
    cmp byte [word_text], '/'
    je .action
    push si
    mov si, word_text
    mov di, name
    mov cx, WORD_MAX + 1
    rep movsb
    pop si
    xor bx, bx
    call next_word
    jc .find
    call access_switch               ; BX=action
    cmp bl, BIOS_SMART_EJECT
    je bad_usage
    call no_more
.find:
    push bx
    call drive_images
    jc smart_fail
    call find_image                  ; BX=index
    mov si, not_found
    jc fail
    or bl, BIOS_SMART_SELECT
    call drive_action
    jc smart_fail
    pop bx
    test bx, bx
    jz .print
    jmp short .change
.action:
    call access_switch
    call no_more
.change:
    call drive_action
    jc smart_fail
    jmp short .print
.show:
    call read_floppies
    jc smart_fail
.print:
    call print_drive
    jmp done

; `word_text` -> BX=action.
access_switch:
    cmp byte [word_text], '/'
    jne bad_usage
    cmp byte [word_text+2], 0
    jne bad_usage
    mov al, [word_text+1]
    mov bx, BIOS_SMART_READONLY
    cmp al, 'R'
    je .done
    mov bx, BIOS_SMART_WRITABLE
    cmp al, 'W'
    je .done
    mov bx, BIOS_SMART_EJECT
    cmp al, 'E'
    jne bad_usage
.done:
    ret

; `name` -> BX=index in the image list, CF=1 if absent. Case does not matter.
find_image:
    xor bx, bx
    mov dx, images + 1
.next:
    cmp bl, [images]
    jae .absent
    mov si, dx
    mov di, name
.char:
    lodsb
    call upcase
    cmp al, [di]
    jne .other
    inc di
    test al, al
    jnz .char
    ret                              ; CF clear after TEST
.other:
    inc bx
    add dx, NAME_SIZE
    jmp short .next
.absent:
    stc
    ret

cmd_wifi:
    call next_word
    jc .status
    mov bx, wifi_commands
    call dispatch
    jmp bad_usage
.status:
    call read_net
    jc smart_fail
    call print_net
    jmp done

wifi_scan:
    call no_more
    mov si, scanning
    mov al, NET_SCAN
    call net_run
    cmp al, NET_RESULTS
    jne net_fail
    call read_networks
    jc smart_fail
    mov si, networks + 1
    mov cl, [networks]
.next:
    mov dx, SSID_SIZE + 1
    call puts_field
    cmp byte [si+SSID_SIZE], 0
    je .line
    push si
    mov si, tag_key
    call puts
    pop si
.line:
    call newline
    add si, NETWORK_SIZE
    dec cl
    jnz .next
    jmp done

wifi_on:
    call no_more
    mov al, NET_CONNECT
wifi_connect:
    mov si, connecting
    call net_run
    cmp al, NET_CONNECTED
    jne net_fail
    call print_net
    jmp done

wifi_off:
    mov al, NET_DISCONNECT
    jmp short wifi_leave
wifi_forget:
    mov al, NET_FORGET
wifi_leave:
    push ax
    call no_more
    pop ax
    xor si, si
    call net_run
    cmp al, NET_FAILED
    jae net_fail
    call print_net
    jmp done

; The rest of the line is the name. It can contain spaces and keeps its case.
wifi_join:
    call wipe_command
    mov di, command + COMMAND_SSID
    xor cx, cx
.skip:
    lodsb
    cmp al, ' '
    je .skip
.char:
    cmp al, 13
    je .trim
    cmp cl, SSID_SIZE - 1
    jae bad_usage
    stosb
    inc cx
    lodsb
    jmp short .char
.trim:
    jcxz .bad
    dec di
    cmp byte [di], ' '
    jne .named
    mov byte [di], 0
    dec cx
    jmp short .trim
.bad:
    jmp bad_usage
.named:
    mov si, ask_password
    call puts
    mov di, command + COMMAND_PASSWORD
    xor cx, cx
; Direct input: DOS neither echoes the password nor acts on Ctrl+C with it.
.key:
    mov ah, 7
    int 21h
    test al, al
    jnz .typed
    mov ah, 7                        ; skip the scan code of a function key
    int 21h
    jmp short .key
.typed:
    cmp al, 13
    je .entered
    cmp al, 8
    je .erase
    cmp al, 27
    je .cancel
    cmp al, 3
    je .cancel
    cmp al, ' '
    jb .key
    cmp al, '~'
    ja .key
    cmp cl, PASSWORD_MAX
    jae .key
    stosb
    inc cx
    mov dl, '*'
    call putc
    jmp short .key
.erase:
    jcxz .key
    dec cx
    dec di
    mov byte [di], 0
    mov si, rubout
    call puts
    jmp short .key
.cancel:
    call wipe_command
    call newline
    mov al, 1
    jmp exit
.entered:
    call newline
    jcxz .join
    cmp cl, PASSWORD_MIN
    jae .join
    call wipe_command
    mov si, short_password
    jmp fail
.join:
    mov al, NET_JOIN
    jmp wifi_connect

; AL=action, SI=text while it runs or 0. Wait for a scan or a connection
; that is already running, then for this one. AL=new state.
net_run:
    push ax
    push si
    call net_wait
    pop si
    test si, si
    jz .send
    call puts_line
.send:
    pop ax
    call net_action
    jc .failed
    call net_wait
    mov al, [net]
    ret
.failed:
    pop bx                           ; return address
    jmp smart_fail

; Ctrl+C leaves the program. The module goes on by itself.
net_wait:
    mov byte [tries], WAIT_TRIES
.next:
    call read_net
    jc .failed
    call net_busy
    jne .done
    mov ah, 0Bh
    int 21h
    call pause
    dec byte [tries]
    jnz .next
    mov ah, 80h
.failed:
    push ax
    call wipe_command
    pop ax
    pop bx
    jmp smart_fail
.done:
    ret

net_fail:
    call net_state
    jmp fail

; Also reached from the menu, which asks on a page of its own.
cmd_ota:
    call no_more
    mov si, ota_question
    call puts
    mov ah, 1
    int 21h
    push ax
    call newline
    pop ax
    call upcase
    cmp al, 'Y'
    mov al, 1
    jne exit
    mov si, ota_next
    call puts
    call ota_start
    jc smart_fail
    jmp ota_wait

; Output through DOS.

puts_line:
    call puts
newline:
    push si
    mov si, line_end
    call puts
    pop si
    ret

; SI=ASCIZ. All registers survive.
puts:
    push ax
    push bx
    push cx
    push dx
    call length
    mov dx, si
    mov bx, 1
    mov ah, 40h
    int 21h
    pop dx
    pop cx
    pop bx
    pop ax
    ret

; Pad SI to DX columns.
puts_field:
    push cx
    call puts_name
    call length
    sub dx, cx
    mov cx, dx
.pad:
    mov dl, ' '
    call putc
    loop .pad
    pop cx
    ret

; An SSID can hold any byte. Print SI without control characters.
puts_name:
    push ax
    push dx
    push si
.next:
    lodsb
    test al, al
    jz .done
    call printable
    mov dl, al
    call putc
    jmp short .next
.done:
    pop si
    pop dx
    pop ax
    ret

putc:
    push ax
    mov ah, 2
    int 21h
    pop ax
    ret

printable:
    cmp al, ' '
    jb .replace
    cmp al, '~'
    jbe .done
.replace:
    mov al, '?'
.done:
    ret

; SI=ASCIZ -> CX=length.
length:
    push si
    mov cx, si
.next:
    cmp byte [si], 0
    lea si, [si+1]
    jne .next
    sub si, cx
    lea cx, [si-1]
    pop si
    ret

; The record of `drive`, fresh from the module.
print_drive:
    mov dl, [drive]
    add dl, 'A'
    call putc
    mov si, colon
    call puts
    call drive_record                ; BX
    mov si, tag_none
    cmp byte [bx], DRIVE_EMPTY
    je .last
    lea si, [bx+1]
    mov dx, NAME_SIZE + 1
    call puts_field
    call access_text
.last:
    jmp puts_line

print_net:
    mov si, wifi_label
    call puts
    call net_state
    call puts
    cmp byte [net+NET_SSID], 0
    je newline
    mov si, saved_as
    cmp byte [net], NET_CONNECTED
    jne .name
    mov si, connected_to
.name:
    call puts
    mov si, net + NET_SSID
    call puts_name
    cmp byte [net], NET_CONNECTED
    jne newline
    mov si, comma
    call puts
    mov si, net + NET_ADDRESS
    call puts
    mov si, comma
    call puts
    mov si, net + NET_SIGNAL
    jmp puts_line

%include "smart.inc"
%include "new.inc"
%include "screen.inc"
%include "menu.inc"

commands:
    dw name_status, cmd_status, name_list, cmd_list
    dw name_time, cmd_time, name_new, cmd_new
    dw name_a, cmd_a, name_a_colon, cmd_a, name_b, cmd_b, name_b_colon, cmd_b
    dw name_wifi, cmd_wifi, name_ota, cmd_ota, name_help, cmd_help, 0
wifi_commands:
    dw name_scan, wifi_scan, name_on, wifi_on, name_off, wifi_off
    dw name_join, wifi_join, name_forget, wifi_forget, 0
name_status:  db 'STATUS',0
name_time:    db 'TIME',0
name_list:    db 'LIST',0
name_new:     db 'NEW',0
name_a:       db 'A',0
name_a_colon: db 'A:',0
name_b:       db 'B',0
name_b_colon: db 'B:',0
name_wifi:    db 'WIFI',0
name_ota:     db 'OTA',0
name_help:    db '/?',0
name_scan:    db 'SCAN',0
name_on:      db 'ON',0
name_off:     db 'OFF',0
name_join:    db 'JOIN',0
name_forget:  db 'FORGET',0

usage:
    db 'Drives, new images, Wi-Fi and updates of the Smart IO module.',13,10,13,10
    db 'SMARTIO                     Open the menu',13,10
    db 'SMARTIO STATUS              Show drives and Wi-Fi',13,10
    db 'SMARTIO TIME                Set DOS date and time from Smart IO (UTC)',13,10
    db 'SMARTIO LIST                List images on the microSD card',13,10
    db 'SMARTIO B name.IMG [/R]     Put an image in drive B, /R read only',13,10
    db 'SMARTIO B /R | /W | /E      Read only, read/write or eject',13,10
    db '                            The same for A. Set drive C in BIOS Setup',13,10
    db 'SMARTIO NEW name.IMG size   Create a floppy of 360, 720 or 1440 KB',13,10
    db '                            or a hard disk of 5 to 256 MB',13,10
    db 'SMARTIO WIFI SCAN           List networks',13,10
    db 'SMARTIO WIFI JOIN network   Ask for the password, connect and save',13,10
    db 'SMARTIO WIFI ON | OFF       Connect to the saved network, disconnect',13,10
    db 'SMARTIO WIFI FORGET         Erase the saved network',13,10
    db 'SMARTIO OTA                 Update the module over Wi-Fi',13,10,0
need_dos:       db 'SMARTIO requires MS-DOS 3.',0
clock_set:      db 'DOS date and time set to UTC.',0
clock_error:    db 'DOS rejected the date or time.',0
need_bios:      db 'SMARTIO requires a BIOS with Smart IO requests.',0
need_video:     db 'The menu requires Smart IO text video. Run SMARTIO /? for commands.',0
not_found:      db 'No such image on the card. Run SMARTIO LIST.',0
ask_password:   db 'Password (Enter if none): ',0
short_password: db 'A password has 8 to 63 characters.',0
ota_question:   db 'Smart IO restarts and waits 5 minutes for an upload.',13,10
                db 'The computer restarts afterwards. Continue (Y/N)? ',0
ota_next:       db 'Upload when Smart IO shows READY. Keep power on.',13,10,0
rubout:         db 8,' ',8,0
line_end:       db 13,10,0
colon:          db ': ',0
comma:          db ', ',0
wifi_label:     db 'Wi-Fi: ',0
saved_as:       db ', network ',0
connected_to:   db ' to ',0

section .bss
; Zero-filled by neither NASM nor DOS. Initialize before the first use.
word_text: resb WORD_MAX + 1
tries:     resb 1
images:    resb 1 + 16 * NAME_SIZE
drive:     resb 1                        ; 0..2 for A..C
drives:    resb (DRIVES + 1) * DRIVE_SIZE ; two fixed-size replies, A/B and C
net:       resb 64
clock:     resb 12
command:   resb COMMAND_SIZE
networks:  resb 1 + 12 * NETWORK_SIZE
page:      resw CELLS
previous:  resw CELLS
