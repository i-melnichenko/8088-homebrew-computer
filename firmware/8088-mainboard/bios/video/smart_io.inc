%include "video/smart_text.inc"

video_description:
    mov si, .narrow
    cmp byte [es:VIDEO_TEXT_MODE], VIDEO_40
    je .done
    mov si, .wide
.done:
    ret
.narrow: db 'TFT + UART 40X25', 0
.wide:   db 'TFT + UART 80X25', 0

; Request a video session without assuming keyboard or card support implies F5.
video_monitor_init:
    mov byte [es:SMART_REQUEST], SMART_DISPLAY
    ret

; AL=1 only after the driver-specific handshake.
video_driver_poll:
    xor al, al
    cmp byte [es:SMART_SESSION], SMART_DISPLAY
    jne .done
    inc al
.done:
    ret

video_menu_ready:
    cmp byte [es:SMART_PHASE], SMART_READY
    ret

; AL=validated BIOS mode. Use the normal F5 word for every mode.
; Return CF=1 if the display link is unavailable or the transfer timed out.
video_driver_mode:
    cmp byte [es:SMART_SESSION], SMART_DISPLAY
    jne .unavailable
    mov ah, TFT_40
    cmp al, VIDEO_40
    je .send
    mov ah, TFT_80
    cmp al, VIDEO_80
    je .send
    mov ah, TFT_CGA
    cmp al, 4
    je .send
    mov ah, TFT_INDEXED
.send:
    mov al, ah
    call tft_control
    cmp byte [es:SMART_PHASE], SMART_READY
    je .done                         ; CF clear
.unavailable:
    stc
.done:
    ret

; A fresh F5h after a timeout can find a rebooted module.
; Keep a matching page intact. A monitor reconnect schedules a full redraw.
video_driver_resume:
    cmp byte [es:OS_RUNNING], 1
    jne .done
    mov al, TFT_RESUME
    cmp byte [es:VIDEO_TEXT_MODE], VIDEO_40
    je .restore
    inc al
.restore:
    call tft_control
    push ds
    xor ax, ax
    mov ds, ax
    mov dx, [0450h]
    pop ds
    jmp video_position
.done:
    ret

video_cursor:
    mov al, TFT_HIDE
    test ch, 20h
    jnz tft_control
    inc al
    jmp tft_control

video_teletype:
    cmp byte [es:VIDEO_GRAPHICS], 0
    je .text
    push ax
    mov al, bl
    and al, 3
    or al, 50h
    call tft_control
    pop ax
.text:
    mov ah, TFT_TEXT
    jmp smart_send_word

; Start a fresh session at disk boot. An absent display keeps 80x25 and F0/F1.
; AX, BX, CX, DX clobbered.
video_driver_boot:
    call smart_irq_reset
    mov byte [es:SMART_TEXT_ONLY], 0
    mov byte [es:SMART_REQUEST], SMART_DISPLAY
    mov byte [es:VIDEO_GRAPHICS], 0
    mov byte [es:SMART_SESSION], 0
    call video_text_start
    jc .fallback
    mov byte [es:SMART_SESSION], SMART_DISPLAY
    mov byte [es:SMART_PHASE], SMART_READY
    mov byte [es:SMART_SETTLE], 0
    call debug_driver_arm
    cmp byte [es:SMART_PHASE], SMART_READY
    je .done                         ; CF=0 when ready
.fallback:
    mov byte [es:SMART_REQUEST], SMART_KEYS
    mov byte [es:SMART_SESSION], 0
    mov byte [es:SMART_PHASE], SMART_IDLE
    mov byte [es:SMART_SETTLE], 0
    stc
.done:
    ret
