; Smart IO records over INT 60h/AH=0Bh. DS=ES=CS.
NAME_SIZE        equ 17                  ; NUL-padded image name
WORD_MAX         equ NAME_SIZE           ; a longer word matches no name
DRIVE_SIZE       equ 1 + NAME_SIZE
DRIVES           equ 3                   ; A, B and C
DRIVE_C          equ 2
DRIVE_EMPTY      equ 0
DRIVE_READONLY   equ 1
DRIVE_WRITABLE   equ 2

SSID_SIZE        equ 33
NETWORK_SIZE     equ SSID_SIZE + 1       ; and a flag for a password
PASSWORD_MIN     equ 8
PASSWORD_MAX     equ 63
COMMAND_SSID     equ 1
COMMAND_PASSWORD equ COMMAND_SSID + SSID_SIZE
COMMAND_SIZE     equ COMMAND_PASSWORD + PASSWORD_MAX + 1

NET_SCAN         equ 1                   ; actions
NET_CONNECT      equ 2
NET_DISCONNECT   equ 3
NET_FORGET       equ 4
NET_JOIN         equ 5
NET_UPDATE       equ 6
NET_SCANNING     equ 1                   ; states
NET_CONNECTING   equ 2
NET_CONNECTED    equ 3
NET_RESULTS      equ 4
NET_FAILED       equ 5                   ; from here on reported only once
OTA_STARTING     equ 10
OTA_LAST         equ 16
NET_SSID         equ 1                   ; offsets in the status
NET_ADDRESS      equ NET_SSID + SSID_SIZE
NET_SIGNAL       equ NET_ADDRESS + 16

WAIT_TICKS       equ 9                   ; half a second between two requests
WAIT_TRIES       equ 90

; Each returns CF=1 and AH=status on failure. Clobbers AX/BX/DI.
; STATUS and LIST also need C. Both queries return two records.
read_drives:
    call read_floppies
    jc request.done
    mov bx, DRIVE_C << 8
    mov di, drives + DRIVE_C * DRIVE_SIZE
    jmp short drive_request
read_floppies:
    xor bx, bx
    jmp short floppy_request
; BL=action for A or B. DOS may still hold data for the image that leaves it.
drive_action:
    mov ah, 0Dh
    int 21h
    mov bh, [drive]
floppy_request:
    mov di, drives
drive_request:
    mov al, BIOS_SMART_DRIVES
    jmp short request
; The images that fit `drive`.
drive_images:
    xor bx, bx
    cmp byte [drive], DRIVE_C
    jne read_images
    inc bx
; BX=0 for floppies, 1 for hard disks.
read_images:
    mov di, images
    mov al, BIOS_SMART_IMAGES
    jmp short request
read_net:
    mov di, net
    mov al, BIOS_SMART_NET_STATUS
    jmp short request
read_networks:
    mov di, networks
    mov al, BIOS_SMART_NET_LIST
request:
    bios_smart_request
.done:
    ret

; -> BX=record of `drive`. Clobbers AX.
drive_record:
    mov al, DRIVE_SIZE
    mul byte [drive]
    add ax, drives
    mov bx, ax
    ret

; AL=action. The module accepts a name and password only with Join. Erase
; them as soon as the BIOS has them.
net_action:
    mov [command], al
    mov di, command
    mov al, BIOS_SMART_NET_COMMAND
    bios_smart_request
; Preserves AX and flags.
wipe_command:
    pushf
    push ax
    push cx
    push di
    mov di, command
    mov cx, COMMAND_SIZE / 2
    xor ax, ax
    rep stosw
    pop di
    pop cx
    pop ax
    popf
    ret

; ZF=1 while a scan or a connection is running. Clobbers AL.
net_busy:
    mov al, [net]
    cmp al, NET_SCANNING
    je .done
    cmp al, NET_CONNECTING
.done:
    ret

; Wait on the BIOS clock without a BIOS or DOS call.
pause:
    push ax
    push bx
    push ds
    xor ax, ax
    mov ds, ax
    mov bx, [046Ch]
.wait:
    mov ax, [046Ch]
    sub ax, bx
    cmp ax, WAIT_TICKS
    jb .wait
    pop ds
    pop bx
    pop ax
    ret

; Update.

ota_start:
    mov ah, 0Dh
    int 21h
    mov al, NET_UPDATE
    jmp short net_action

; The module restarts into its updater, which draws its own page and answers
; only status requests, then restarts into the normal firmware. Until then
; DOS, video and keyboard calls would wait for a display that is gone. UART
; still works. A computer restart opens the drives and the display again.
ota_wait:
    mov byte [net], 0
    xor dx, dx                       ; DL=last state, DH=1 once it restarted
    mov byte [tries], WAIT_TRIES
.next:
    call pause
    push dx
    call read_net
    pop dx
    jc .silent
    mov al, [net]
    cmp al, OTA_STARTING
    jb .normal
    mov dh, 1
    mov byte [tries], WAIT_TRIES
    cmp al, dl
    je .next
    cmp al, OTA_LAST
    ja .next
    mov dl, al
    push dx
    call net_state
    bios_uart_print si
    bios_uart_print space
    bios_uart_print net + NET_ADDRESS
    bios_uart_print line_end
    pop dx
    jmp .next
.silent:
    mov dh, 1
    jmp short .retry
.normal:
    test dh, dh
    jnz restart                      ; back in the normal firmware
.retry:
    dec byte [tries]
    jnz .next
    bios_uart_print err_link
    bios_uart_print line_end
restart:
    cli
    jmp 0FFFFh:0000h

; Texts. They fit the 18 columns of the right pane.

; BX=drive record -> SI=access mode. Preserves BX.
access_text:
    mov si, access_ro
    cmp byte [bx], DRIVE_READONLY
    je .done
    mov si, access_rw
    cmp byte [bx], DRIVE_WRITABLE
    je .done
    mov si, err_image
.done:
    ret

; SI=image name -> DI=text if a drive holds it, otherwise 0. Clobbers AX.
image_tag:
    push bx
    push cx
    mov bx, drives
    mov ax, tag_a
.next:
    cmp byte [bx], DRIVE_EMPTY
    je .other
    push si
    lea di, [bx+1]
    mov cx, NAME_SIZE
    repe cmpsb
    pop si
    mov di, ax
    je .done
.other:
    add ax, tag_b - tag_a
    add bx, DRIVE_SIZE
    cmp bx, drives + DRIVES * DRIVE_SIZE
    jb .next
    xor di, di
.done:
    pop cx
    pop bx
    ret

; `net` -> SI=text. Clobbers BX.
net_state:
    mov si, state_unknown
    mov bl, [net]
    cmp bl, OTA_LAST
    ja .done
    xor bh, bh
    shl bx, 1
    mov si, [states+bx]
.done:
    ret

; AH=status of a failed request -> SI=what happened, DI=what to do or 0.
smart_error:
    mov bl, ah
    cmp bl, (error_texts.end - error_texts) / 4
    jb .known
    xor bl, bl                       ; 80h, no answer or a damaged one
.known:
    xor bh, bh
    shl bx, 1
    shl bx, 1
    mov si, [error_texts+bx]
    mov di, [error_texts+bx+2]
    ret

error_texts:
    dw err_link, 0, err_card, 0, err_fat, 0, err_empty, fix_empty
    dw err_image, 0, err_transfer, 0, err_command, 0, err_locked, 0
    dw err_transfer, 0, err_link, 0, err_used, fix_used, err_settings, 0
    dw err_none, fix_none, err_sync, 0, err_clock, 0
.end:
err_link:     db 'Smart IO not ready',0
err_card:     db 'SD card not ready',0
err_fat:      db 'Cannot mount FAT',0
err_empty:    db 'No images',0
fix_empty:    db 'Put .IMG in root',0
err_image:    db 'Image unavailable',0
err_transfer: db 'SD transfer failed',0
err_command:  db 'Request rejected',0
err_locked:   db 'Image is read only',0
err_used:     db 'Image is in use',0
fix_used:     db 'Other drive has it',0
err_settings: db 'Settings error',0
err_none:     db 'No disk inserted',0
fix_none:     db 'Select an image',0
err_sync:     db 'Waiting for NTP. Try again shortly.',0
err_clock:    db 'Clock unavailable. Connect to Wi-Fi first.',0

states:
    dw state_offline, scanning, connecting, state_connected, scanning
    dw state_no_scan, state_no_saved, state_no_join, state_no_save, state_no_networks
    dw ota_starting, ota_ready, ota_ready, ota_writing, ota_failed, ota_done, ota_expired
state_offline:     db 'Disconnected',0
scanning:          db 'Scanning...',0
connecting:        db 'Connecting...',0
state_connected:   db 'Connected',0
state_no_scan:     db 'Scan failed',0
state_no_saved:    db 'No saved network',0
state_no_join:     db 'Connection failed',0
state_no_save:     db 'Save failed',0
state_no_networks: db 'No networks found',0
state_unknown:     db 'Unknown state',0
ota_starting:      db 'Starting OTA...',0
ota_ready:         db 'Ready for upload',0
ota_writing:       db 'Writing firmware...',0
ota_failed:        db 'OTA startup failed',0
ota_done:          db 'Update complete',0
ota_expired:       db 'Update timed out',0

access_ro: db 'Read only',0
access_rw: db 'Read / write',0
tag_a:     db 'drive A',0
tag_b:     db 'drive B',0
           db 'drive C',0
tag_key:   db 'key',0
tag_none:  db '-',0
tag_hard_disk: db 'hard disk',0
space:     db ' ',0
