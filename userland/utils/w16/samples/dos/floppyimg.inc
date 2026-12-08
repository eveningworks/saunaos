; floppyimg.inc -- a small FAT12 floppy image written out byte by byte, for the DOS window's Drives menu
; (docs/design/dos-design.md): a 360 KB 5.25" disk -- DOS's own layout, which kernel/fs/fat32.c's FAT12
; and base/ufatimg.c read -- holding one file, README.TXT, in its root. disk1.asm and disk2.asm define
; VOLUME (the label, 11 characters) and TEXT, and include this: two disks with the same file and
; different words make a disk swap something a program can be seen to notice.
        bits 16
        org 0

%define SECTORS 720                     ; 40 cylinders, 2 heads, 9 sectors a track
%define FAT_SECTORS 2
%define ROOT_ENTRIES 112                ; 7 sectors
%define DATA (1 + 2 * FAT_SECTORS + ROOT_ENTRIES * 32 / 512)

%macro padded 2                                 ; a field of %2 bytes, space-padded
%%s:    db %1
        times %2 - ($ - %%s) db ' '
%endmacro
%macro fat 0                                    ; the media byte's entries, then README.TXT's one cluster
        db 0xFD, 0xFF, 0xFF, 0xFF, 0x0F, 0x00
        times FAT_SECTORS * 512 - 6 db 0
%endmacro

; The boot sector: a jump, the BIOS parameter block, an extended boot record, the signature.
        db 0xEB, 0x3C, 0x90
        padded 'SAUNAOS', 8
        dw 512                                  ; bytes a sector
        db 2                                    ; sectors a cluster
        dw 1                                    ; reserved sectors
        db 2                                    ; FATs
        dw ROOT_ENTRIES
        dw SECTORS
        db 0xFD                                 ; the media: 360 KB
        dw FAT_SECTORS
        dw 9                                    ; sectors a track
        dw 2                                    ; heads
        dd 0                                    ; hidden sectors
        dd 0
        db 0, 0, 0x29                           ; drive, reserved, an extended boot record
        dd 0x5A0A0001                           ; the serial number
        padded VOLUME, 11
        padded 'FAT12', 8
        times 510 - ($ - $$) db 0
        db 0x55, 0xAA

        fat
        fat

; The root directory: the volume label, then README.TXT -- cluster 2, its size, 2026-12-08 12:00.
root:   padded VOLUME, 11
        db 0x08
        times 32 - 12 db 0
        db 'README  TXT', 0x20
        times 10 db 0
        dw 0x6000, 0x5D88                       ; written: 12:00:00, 2026-12-08
        dw 2                                    ; the first cluster
        dd text_end - text
        times ROOT_ENTRIES * 32 - ($ - root) db 0

; Cluster 2: the file.
text:   db TEXT, 13, 10
text_end:
        times SECTORS * 512 - ($ - $$) db 0
