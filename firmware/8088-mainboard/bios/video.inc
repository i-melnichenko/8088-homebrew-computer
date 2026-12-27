; Local video interface for the monitor and INT 10h. ES=BIOS state.
; Bind a driver here. UART mirroring and the logical page belong to the BIOS.
; The monitor uses 40x25. video_driver_mode selects AL=1, 3, 4 or 13h, CF=1 on failure.
; The logical page is committed only after the driver acknowledges it.
VIDEO_COLS equ 40
VIDEO_ROWS equ 25
VIDEO_40   equ 01h
VIDEO_80   equ 03h
UI_NEW     equ 1
UI_UPDATE  equ 2
UI_TERMINAL equ 3                    ; clear 40x25, black, show text as it arrives
;
; video_monitor_init / video_driver_poll: DS=ROM. Input is polled separately.
; Poll returns AL=1 if a display is ready, else 0. video_driver_boot sets CF
; on failure. Both may clobber AX/BX/CX/DX/SI. Menu bursts wait for ZF=1
; from video_menu_ready. video_menu_begin takes AL=UI_NEW (clear menu),
; UI_UPDATE (retain) or UI_TERMINAL (clear to black and stream text).
; video_menu_end publishes the completed frame.
; video_position (DH:DL), video_attr/literal/teletype (AL, BL=graphics ink),
; video_cursor (CH), video_scroll: DS arbitrary, preserve all except AX/flags.
; Position also preserves AX. Literal and teletype must preserve AL for UART.
; These operations are inert when the driver has no live output.
; Graphics entry points and validation are described in pc/graphics.inc.
; The updater builds the same text operations into its SRAM image.
; Its driver opens the display with video_text_start (CF=unavailable)
; and clears VIDEO_ACTIVE on a failed transfer. No ROM or IRQ dependencies.
%ifdef RAM_FLASHER
%include "video/smart_flasher.inc"
%else
%include "video/smart_io.inc"
%include "video/smart_graphics.inc"

video_monitor_poll:
    call video_driver_poll
    cmp al, [es:VIDEO_ACTIVE]
    je .done
    mov [es:VIDEO_ACTIVE], al
    mov byte [es:VIDEO_TEXT_MODE], VIDEO_40
    mov byte [es:UI_PAGE], 0FFh
    mov byte [es:MENU_DIRTY], 1
    call drives_session
    jmp video_text_bda
.done:
    ret

video_boot:
    call video_driver_boot
    jc .uart
    mov byte [es:VIDEO_ACTIVE], 1
    mov al, VIDEO_80
    call video_select_text
    jnc .done
.uart:
    mov byte [es:VIDEO_ACTIVE], 0
    call video_text_bda
.done:
    ret

; DS=ROM, ES=state, AL=request. AX/BX/CX/DX/SI and flags clobbered.
video_select_text:
    cmp byte [es:VIDEO_ACTIVE], 0
    jne .local
    cmp al, VIDEO_80
    je .commit
    stc
    ret
.local:
    push ax
    call video_driver_mode
    pop ax
    jc .failed
.commit:
    mov [es:VIDEO_TEXT_MODE], al
    mov byte [es:VIDEO_GRAPHICS], 0
    call video_text_bda
    clc
.failed:
    ret

; Return to the last text geometry if a graphics session is lost.
video_end_graphics:
    cmp byte [es:VIDEO_GRAPHICS], 0
    je .done
    mov byte [es:VIDEO_GRAPHICS], 0
    jmp video_text_bda
.done:
    ret

; CF=1 if the position DX is outside the page. DS=0.
video_on_page:
    cmp [0484h], dh
    jb .done
    cmp dl, [044Ah]
    cmc
.done:
    ret

; Show the cursor of the BDA. One outside the page is hidden, as on the
; IBM PC. DS=0. All registers preserved but AX.
video_show_cursor:
    push cx
    push dx
    mov dx, [0450h]
    mov ch, [0461h]
    call video_on_page
    jc .hide
    call video_position
    jmp short .shape
.hide:
    mov ch, 20h
.shape:
    call video_cursor
    pop dx
    pop cx
    ret

; Publish page zero as one coherent record.
; DS preserved, clobbers AX. Page sizes are the actual byte counts in RAM.
video_text_bda:
    push ds
    LOAD_BDA ax
    mov ds, ax
    mov word [0450h], 0
    mov word [0460h], 0607h
    mov byte [0466h], 30h
    mov byte [0484h], VIDEO_ROWS - 1
    cmp byte [es:VIDEO_ACTIVE], 0
    je .wide
    cmp byte [es:VIDEO_TEXT_MODE], VIDEO_80
    je .wide
    mov byte [0449h], VIDEO_40
    mov word [044Ah], 40
    mov word [044Ch], 40 * VIDEO_ROWS * 2
    jmp short .done
.wide:
    mov byte [0449h], VIDEO_80
    mov word [044Ah], 80
    mov word [044Ch], 80 * VIDEO_ROWS * 2
.done:
    pop ds
    ret
%endif
