; Monitor display policy. DS=ROM, ES=state. The OS negotiates its own video.
; SMART_VIDEO means that the ESP32 answered F5, not that glass is attached.
ui_select:
    mov al, [es:SMART_VIDEO]
    mov ah, al
%ifdef UI_TFT_ONLY
    mov ah, 1
%elifdef UI_AUTO
    cmp byte [es:UI_LCD], 0
    je .selected
    xor ah, ah
.selected:
%endif
    cmp al, [es:UI_LINK]
    jne .change
    cmp ah, [es:UI_ACTIVE]
    je .done
.change:
    mov [es:UI_LINK], al
    mov [es:UI_ACTIVE], ah
    mov byte [es:UI_PAGE], 0FFh
    mov byte [es:MENU_DIRTY], 1
    test ah, ah
    jz .done
    cmp byte [es:MENU_PAGE], PAGE_INFO
    jne .done
    ; Returning from the scrolling LCD list keeps Info selected on the TFT.
    mov byte [es:MENU_PAGE], PAGE_MENU
.done:
    ret

%ifdef UI_AUTO
; Sticky until reset. Ignore F2 without a video session.
ui_toggle:
    cmp byte [es:SMART_VIDEO], 0
    je .done
    xor byte [es:UI_LCD], 1
.done:
    xor al, al
    ret
%endif

; ES:DI=LCD buffer. CF set to use the usual diagnostic/status rows.
ui_lcd_status:
    mov al, [es:MENU_PAGE]
    cmp al, PAGE_SD_BUSY
    je .busy
    cmp al, PAGE_CONFIRM
    jbe .panel
    cmp al, PAGE_BOOT
    je .panel
    cmp al, PAGE_IMAGES
    je .panel
    stc
    ret
.busy:
    mov si, sd_title
    call menu_line
    mov si, sd_wait
    call menu_line
    cmp byte [es:SD_JOB], SD_LIST
    jne .mount
    mov al, ' '
    mov cx, 40
    rep stosb
    clc
    ret
.mount:
    mov si, SD_FILENAME
    call menu_ram_line
    mov si, ui_booting
    call menu_line
    clc
    ret
.panel:
    mov si, ui_lcd_title
    call menu_line
    mov si, info_ram
    call info_line
    mov si, ui_lcd_online
    cmp byte [es:SMART_VIDEO], 0
    jne .link
    mov si, ui_lcd_wait
.link:
    call menu_line
    mov si, ui_lcd_hint
    call menu_line
    clc
    ret

ui_lcd_title: db '8088 BIOS ', BIOS_VERSION, 0
ui_lcd_online: db 'SMART IO CONNECTED',0
ui_lcd_wait: db 'WAITING FOR SMART IO',0
ui_booting: db 'BOOTING SYSTEM',0
%ifdef UI_AUTO
ui_lcd_hint: db 'F2 SWITCH DISPLAY',0
%else
ui_lcd_hint: db 'UART 9600 8N1',0
%endif
