; INT 15h/AH=C0h. Keep the table readable at F000:E6F5 even without INT 15h.
PC_MODEL_XT equ 0FEh
PC_CONFIG_SEGMENT equ 0F000h
PC_CONFIG_OFFSET equ 0E6F5h
PC_CONFIG_ROM equ PC_CONFIG_OFFSET - (ROM_SEGMENT - PC_CONFIG_SEGMENT) * 16

times PC_CONFIG_ROM - ($ - $$) db 0FFh
pc_configuration:
    dw .end - .model                ; bytes following the length word
.model:
    db PC_MODEL_XT, 0, 0            ; model, submodel, initial BIOS revision
    times 5 db 0                    ; no optional system services advertised
.end:

pc_system:
    API_ENTER
    cmp ah, 0C0h
    jne api_error
    mov byte [ss:bp - 1], 0         ; AH=0, preserve AL
    mov word [ss:bp - 16], PC_CONFIG_SEGMENT
    mov word [ss:bp - 4], PC_CONFIG_OFFSET
    jmp api_board_ok
