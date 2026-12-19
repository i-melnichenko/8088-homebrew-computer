; INT 60h/0Bh is optional on older ROMs. They never poll the mailbox,
; so the same utilities can ignore their unsupported-service response.
%macro smart_owner 1
    mov bx, 5349h
    mov dx, PORT
    mov ax, 0B00h + %1
    int 60h
%endmacro
