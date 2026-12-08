; discimg.inc -- a small ISO 9660 disc image written out byte by byte, for the DOS window's Drives menu
; (docs/design/dos-design.md): one file, README.TXT, in the root. disc1.asm and disc2.asm define
; VOLUME (the label, at most 11 characters a DOS label holds) and TEXT, and include this; two discs with
; the same file and different words make a disc swap something a program can be seen to notice.
;
; The image is what kernel/fs/iso9660.c and base/uiso.c read: sixteen empty sectors, the primary volume
; descriptor (its root directory record), the set terminator, both path tables, the root directory and
; the file -- 2048-byte sectors, every number both-endian where ISO 9660 says so.
        bits 16
        org 0

%define SECTOR 2048
%define ROOT_LBA 20
%define FILE_LBA 21
%define SECTORS 22

%macro both16 1
        dw (%1)
        db ((%1) >> 8) & 0xFF, (%1) & 0xFF
%endmacro
%macro both32 1
        dd (%1)
        db ((%1) >> 24) & 0xFF, ((%1) >> 16) & 0xFF, ((%1) >> 8) & 0xFF, (%1) & 0xFF
%endmacro
%macro date7 0                                  ; 2026-12-08 12:00:00 UTC, as a directory record has it
        db 126, 12, 8, 12, 0, 0, 0
%endmacro
; A directory record: its extent, its length, its flags (2: a folder), its name's bytes.
%macro record 4
%%start:
        db %%end - %%start
        db 0
        both32 %1
        both32 %2
        date7
        db %3, 0, 0
        both16 1
        db %%name_end - %%name
%%name: db %4
%%name_end:
        times ($ - %%start) & 1 db 0                ; a record is an even number of bytes
%%end:
%endmacro
%macro padded 2                                 ; a d-string field of %2 bytes, space-padded
%%s:    db %1
        times %2 - ($ - %%s) db ' '
%endmacro

        times 16 * SECTOR db 0                  ; the system area

; Sector 16: the primary volume descriptor.
pvd:    db 1, 'CD001', 1, 0
        padded 'SAUNAOS', 32                    ; the system identifier
        padded VOLUME, 32
        times 8 db 0
        both32 SECTORS                          ; the volume's size, in sectors
        times 32 db 0
        both16 1                                ; one disc in the set
        both16 1                                ; ...and this is it
        both16 SECTOR
        both32 10                               ; the path table: one 10-byte entry
        dd 18, 0                                ; the little-endian table, and no optional one
        db 0, 0, 0, 19, 0, 0, 0, 0              ; the big-endian one, at 19 (big-endian)
        record ROOT_LBA, SECTOR, 2, 0           ; the root directory
        padded ' ', 128                         ; the volume set
        padded 'SAUNAOS', 128                   ; the publisher
        padded ' ', 128                         ; the data preparer
        padded ' ', 128                         ; the application
        padded ' ', 37                          ; the copyright, abstract and bibliographic files
        padded ' ', 37
        padded ' ', 37
        times 4 db '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', '0', 0
        db 1                                    ; the file structure's version
        times SECTOR - ($ - pvd) db 0

; Sector 17: the set's terminator.
        db 255, 'CD001', 1
        times SECTOR - 7 db 0

; Sectors 18 and 19: the path tables, the root alone in each.
        db 1, 0
        dd ROOT_LBA
        dw 1
        db 0, 0
        times SECTOR - 10 db 0
        db 1, 0
        db 0, 0, 0, ROOT_LBA
        db 0, 1
        db 0, 0
        times SECTOR - 10 db 0

; Sector 20: the root directory -- ".", "..", README.TXT.
root:   record ROOT_LBA, SECTOR, 2, 0
        record ROOT_LBA, SECTOR, 2, 1
        record FILE_LBA, text_end - text, 0, 'README.TXT;1'
        times SECTOR - ($ - root) db 0

; Sector 21: the file.
text:   db TEXT, 13, 10
text_end:
        times SECTOR - (text_end - text) db 0
