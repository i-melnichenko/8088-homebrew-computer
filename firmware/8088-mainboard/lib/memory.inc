; Rev2 has up to five consecutive 128-KiB banks at 00000h..9FFFFh.
; Offsets below are relative to the BIOS bank selected by POST or relocated
; at OS boot. Application stacks do not determine this bank.
RAM_END         equ 0A0000h

RAM_SEGMENT      equ 0850h
BIOS_STATE_BASE  equ RAM_SEGMENT * 16
BIOS_STATE_SIZE  equ 0200h
STATE_END_OFFSET  equ 0300h
FLASHER_BASE    equ BIOS_STATE_BASE + STATE_END_OFFSET
SRAM_STACK_TOP   equ 0FFFEh
SRAM_STACK_BOTTOM equ 0FC00h

; 0000..03FF IVT, 0400..04FF BDA; 8000..81FF protected IRQ runtime state.
; 8500..86FF monitor state; 8700..87FF API state; 8800..FBFF flasher/diagnostic scratch.
; After PC relocation the write-through microSD cache reuses 8800..E7FF, the
; copy of the text page and the cache flags E800..F7FF and the debugger owns
; F800..FBFF (frame, saved INT 1 and private stack).
; FC00h..FFFFh is reserved for BIOS stack use.
FLASHER_MAX_SIZE equ SRAM_STACK_BOTTOM - FLASHER_BASE

ROM_SEGMENT equ 0F800h

; The BDA bank pointer is zero in the monitor. Boot relocates the upper
; 32 KiB of the first segment to the top of usable RAM.
BIOS_BANK_POINTER equ 04F0h
BIOS_BANK_SIGNATURE equ 04F2h
%macro LOAD_BANK 1
    push es
    mov %1, 0                      ; preserve flags
    mov es, %1
    mov %1, [es:BIOS_BANK_POINTER]
    pop es
%endmacro
%macro LOAD_STATE 1
    LOAD_BANK %1
    add %1, RAM_SEGMENT
%endmacro
; Runtime routines use ES=bank without relying on the application's SS.
%macro RUNTIME_ENTER 0
    push es
    push ax
    LOAD_BANK ax
    mov es, ax
    pop ax
%endmacro
%macro RUNTIME_LEAVE 0
    pop es
%endmacro

%macro LOAD_BDA 1
    mov %1, 0
%endmacro
