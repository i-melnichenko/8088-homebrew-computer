BITS 16
CPU 8086
ORG 0

; Supplied by Make/CI, never a release number hardcoded in the ROM sources.
%ifndef BIOS_VERSION
    %error "BIOS_VERSION is required; build with make"
%endif
%strlen BIOS_VERSION_LENGTH BIOS_VERSION
%if BIOS_VERSION_LENGTH < 1 || BIOS_VERSION_LENGTH > 9
    %error "BIOS_VERSION must be 1..9 characters to fit the LCD status row"
%endif
%assign BIOS_VERSION_INDEX 1
%rep BIOS_VERSION_LENGTH
    %substr BIOS_VERSION_CHAR BIOS_VERSION BIOS_VERSION_INDEX, 1
    %if !((BIOS_VERSION_CHAR >= 'a' && BIOS_VERSION_CHAR <= 'z') || (BIOS_VERSION_CHAR >= 'A' && BIOS_VERSION_CHAR <= 'Z') || (BIOS_VERSION_CHAR >= '0' && BIOS_VERSION_CHAR <= '9') || BIOS_VERSION_CHAR = '.' || BIOS_VERSION_CHAR = '-' || BIOS_VERSION_CHAR = '_')
        %error "BIOS_VERSION may contain only ASCII letters, digits, dots, hyphens or underscores"
    %endif
    %assign BIOS_VERSION_INDEX BIOS_VERSION_INDEX + 1
%endrep

; The reset vector jumps here at F800:0000. The monitor executes in ROM;
; only its packet buffers, upload state, and user programs occupy SRAM.
jmp start

%include "lcd.inc"
%include "memory.inc"
%define BIOS_IRQ_UART_DRIVER 1
%include "uart16550.inc"

; Initialize the selected board revision and enter the menu.
start:
    cli
    cld
    mov ax, cs
    mov ds, ax
    xor ax, ax
    mov es, ax
    cmp word [es:0472h], PC_WARM_FLAG
    je pc_warm_start
    jmp ram_detect

%include "utils/ram_detect.inc"

ram_detected:
    ; Detection returns ES=bank base, BP=usable bank mask. First stack use.
    mov ax, es
    mov ss, ax
    mov sp, SRAM_STACK_TOP
    push bp
    call uart_initialize
    call lcd_initialize
    call api_initialize
    pop bp
    jmp monitor_ready

%include "state.inc"
%include "monitor.inc"
; Reuse the ROM sector CRC table for framed UART. The stand-alone SRAM
; flasher must continue to compute its CRC without reading ROM.
%define MONITOR_CRC_TABLE sd_crc_table
%include "uart/framing.inc"
%include "uart/protocol.inc"
%include "keyboard.inc"
%include "smart_io.inc"
%include "smart_keyboard.inc"
%include "video.inc"
%include "uart/keyboard.inc"
%include "uart/memory_read.inc"
%include "uart/memory_write.inc"
%include "uart/ram.inc"
%include "irq_test.inc"
%include "uart/irq_test.inc"
%include "menu.inc"
%include "boot_menu.inc"
%include "ui/status.inc"
%include "ui/menu.inc"
%include "menu_irq.inc"
%include "utils/memory_check.inc"
%include "utils/pic_detect.inc"
%include "utils/pit_detect.inc"
%include "runtime.inc"
%include "uart/info.inc"
%include "info.inc"
%include "api.inc"
%include "pc.inc"
%include "debugger.inc"
%include "debugger/smart_io.inc"
%include "uart/flasher_mode.inc"

; 8088 reset vector at physical FFFF0h = EEPROM offset 7FF0h.
times 7FF0h - ($ - $$) db 0FFh
    jmp ROM_SEGMENT:0000h
    db '12/26/26'                    ; BIOS date at F000:FFF5

times 7FFEh - ($ - $$) db 0FFh
    db PC_MODEL_XT                   ; same model as INT 15h/AH=C0h

; Complete 32 KiB image for the 28C256 EEPROM.
times 8000h - ($ - $$) db 0FFh
