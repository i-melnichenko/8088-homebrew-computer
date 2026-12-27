; PC/XT boot services. All persistent fields are in the reserved BIOS bank,
; never relative to a caller's stack. UART write permission is explicit.
PC_MOUNTED equ 800Fh
PC_MODE equ 8010h
PC_PENDING equ 8011h
PC_REQUEST equ 8012h
PC_LBA equ 8014h
PC_RECEIVED equ 8016h
PC_ERROR equ 8018h              ; current transport result
PC_WRITABLE equ 8019h           ; the UART disk in A
PC_SD equ 801Ah                 ; 1=Smart IO image
PC_SD_BOOT equ 801Bh            ; PC_SECTOR already holds verified boot sector
PC_LAST equ 801Ch               ; last INT 13h status by DL, two bytes
PC_CHANGED equ 801Eh            ; unreported disk change by DL, two bytes
PC_CACHE_VALID equ 8020h
PC_CACHE_LENGTH equ 8021h
PC_BOOT_SEQUENCE equ 8023h
PC_BOOT_VALID equ 8024h
PC_CLOCK_SET equ 8025h        ; BDA initialized from RTC or explicitly set
SD_START equ 8026h
SD_OPERATION equ 8028h
SD_WAIT equ 8029h
SD_VICTIM equ 802Ah
SD_MEDIA equ 802Ch             ; two format indices, independent of UART A
PC_UART_MEDIA equ 802Eh
SD_TAGS equ 8030h
SD_DRIVES equ 80A0h            ; mode/name records of A, B and C after cache tags
PC_CACHE_DATA equ 8200h             ; exact last DISK_DATA payload, <=125 bytes
SD_HIGHS equ 8280h             ; upper word of each cache tag, FFFFh=empty slot
; Reply of SD_HARD: the INT 41h table with the access mode in its reserved
; last byte, the number of sectors and the file name for the record of C.
HD_TABLE equ 82E0h
HD_HEADS equ HD_TABLE + 2
HD_SECTORS equ HD_TABLE + 14
HD_MODE equ SD_DRIVES + SD_DRIVE_C * SD_RECORD
HD_TOTAL equ HD_TABLE + 16
HD_SIZE equ 20
SD_HIGH equ HD_TABLE + HD_SIZE ; upper word of the sector address, zero between requests
PC_SECTOR equ 8300h


%include "pc/time.inc"
%include "pc/console.inc"
%include "pc/graphics.inc"
%include "pc/sd.inc"
%include "pc/disk.inc"
%include "pc/disk_transport.inc"
%include "pc/system.inc"
%include "pc/geometry.inc"
%include "pc/boot.inc"
