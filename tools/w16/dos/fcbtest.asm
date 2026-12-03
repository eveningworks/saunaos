; fcbtest.com -- DOS's FCB calls, TRUENAME and their neighbours, for tools/hostchecks/dos16_hostcheck.py:
; 29h's parse (separators, a drive, wildcards, the keep bits); a file created, written, opened and read
; record by record through an FCB, at random and in blocks, cut short with 28h, its bytes then read
; back through a handle; an FCB copied after its original was closed; 11h/12h finds (normal, extended
; with folders, the volume label, no "." in a root); 17h's wildcard rename and 13h's wildcard delete;
; TRUENAME; 59h after a find ran out; a handle find's name in capitals; 69h; 26h's new PSP. Prints
; "FCB OK" and ends with 0, or names the step that failed and ends with 1. Runs in a folder of its own,
; drive C: (labelled TESTDISK by the host check).
        bits 16
        org 0x100

%macro expect_al 2                      ; AL must be %1, else fail naming %2
        mov dx, %2
        cmp al, %1
        jne bad
%endmacro
%macro expect 3                         ; the word %1 must be %2
        mov dx, %3
        cmp word %1, %2
        jne bad
%endmacro
%macro dos 1
        mov ah, %1
        int 21h
%endmacro
%macro set_dta 1
        mov dx, %1
        dos 1Ah
%endmacro
%macro fcb_call 2                       ; AH %1 on the FCB at %2
        mov dx, %2
        dos %1
%endmacro
%macro same 3                           ; %3 bytes at %1 and %2 must match (ZF)
        mov si, %1
        mov di, %2
        mov cx, %3
        repe cmpsb
%endmacro

; --- 29h -----------------------------------------------------------------------------
        mov si, p_full                  ; " ;c:data.txt rest": the separator skipped, SI at " rest"
        mov di, f1
        mov ax, 2901h
        int 21h
        expect_al 0, s_parse
        cmp si, p_full + 12
        jne bad
        cmp byte [f1], 3
        jne bad
        same f1 + 1, n_data, 11
        mov dx, s_parse
        jne bad
        mov si, p_wild                  ; "*.D?T": a wildcard, the default drive
        mov di, f2
        mov ax, 2900h
        int 21h
        expect_al 1, s_parse_wild
        cmp byte [f2], 0
        jne bad
        same f2 + 1, n_wild, 11
        mov dx, s_parse_wild
        jne bad
        mov si, p_nodrive               ; "q:x": no drive Q:
        mov di, f2
        mov ax, 2900h
        int 21h
        expect_al 0FFh, s_parse_drive
        mov si, p_empty                 ; nothing, with all three keep bits: the FCB as it was
        mov di, f3
        mov ax, 290Eh
        int 21h
        expect_al 0, s_parse_keep
        cmp byte [f3], 3
        jne bad
        same f3 + 1, n_keep, 11
        mov dx, s_parse_keep
        jne bad
        mov si, p_ext                   ; ".BAS": no name, an extension -- not a folder
        mov di, f2
        mov ax, 2900h
        int 21h
        expect_al 0, s_parse_ext
        same f2 + 1, n_ext, 11
        mov dx, s_parse_ext
        jne bad
        mov si, p_short                 ; "ab.c": blank-padded
        mov di, f2
        mov ax, 2900h
        int 21h
        expect_al 0, s_parse
        same f2 + 1, n_short, 11
        mov dx, s_parse
        jne bad

; --- create, write records, close ------------------------------------------------------
        fcb_call 16h, f1                ; DATA.TXT on C:
        expect_al 0, s_create
        mov word [f1 + 0Eh], 4          ; records of 4
        set_dta abcdefgh
        fcb_call 15h, f1
        expect_al 0, s_write
        set_dta abcdefgh + 4
        fcb_call 15h, f1
        expect_al 0, s_write
        expect [f1 + 10h], 8, s_write   ; the size it now has
        fcb_call 10h, f1
        expect_al 0, s_close

; --- open, read in order, at random, in blocks -----------------------------------------
        mov byte [f1], 0                ; the default drive: open sets the real one
        fcb_call 0Fh, f1
        expect_al 0, s_open
        expect [f1 + 0Eh], 128, s_open
        expect [f1 + 10h], 8, s_open
        cmp byte [f1], 3
        jne bad
        mov word [f1 + 0Eh], 4
        mov byte [f1 + 20h], 0
        set_dta buf
        fcb_call 14h, f1
        expect_al 0, s_seq
        expect [buf], "AB", s_seq
        fcb_call 14h, f1
        expect_al 0, s_seq
        expect [buf], "EF", s_seq
        fcb_call 14h, f1
        expect_al 1, s_seq              ; the end: nothing left

        mov word [f1 + 0Eh], 3          ; record 2 of 3 bytes is "GH" and a zero
        mov word [f1 + 21h], 2
        mov word [f1 + 23h], 0
        mov byte [buf + 2], 'x'
        fcb_call 21h, f1
        expect_al 3, s_random
        expect [buf], "GH", s_random
        cmp byte [buf + 2], 0
        jne bad
        cmp byte [f1 + 20h], 2          ; the random record became the current one
        jne bad
        fcb_call 23h, f1                ; 8 bytes are 3 records of 3
        expect_al 0, s_size
        expect [f1 + 21h], 3, s_size
        mov word [f1 + 0Ch], 1          ; block 1, record 5: record 133
        mov byte [f1 + 20h], 5
        fcb_call 24h, f1
        expect [f1 + 21h], 133, s_setrand
        expect [f1 + 23h], 0, s_setrand

        mov word [f1 + 0Eh], 2          ; 10 records of 2 from record 1: three are there
        mov word [f1 + 21h], 1
        mov cx, 10
        fcb_call 27h, f1
        expect_al 1, s_block
        cmp cx, 3
        jne bad
        expect [buf], "CD", s_block
        expect [buf + 4], "GH", s_block
        expect [f1 + 21h], 4, s_block
        mov word [f1 + 21h], 3          ; no records written: the file ends at record 3, 6 bytes
        xor cx, cx
        fcb_call 28h, f1
        expect_al 0, s_cut
        expect [f1 + 10h], 6, s_cut
        mov word [f1 + 0Eh], 1          ; "Z" at byte 6
        mov word [f1 + 21h], 6
        set_dta letter_z
        fcb_call 22h, f1
        expect_al 0, s_rwrite
        expect [f1 + 10h], 7, s_rwrite
        fcb_call 10h, f1
        expect_al 0, s_close

        mov ax, 3D00h                   ; the bytes, through a handle
        mov dx, z_data
        int 21h
        mov dx, s_handle
        jc bad
        mov bx, ax
        mov cx, 16
        mov dx, buf
        dos 3Fh
        mov dx, s_handle
        cmp ax, 7
        jne bad
        same buf, abcdefz, 7
        mov dx, s_handle
        jne bad
        dos 3Eh

; --- a copy of an FCB whose original was closed ------------------------------------------
        fcb_call 0Fh, f1
        expect_al 0, s_stale
        mov si, f1
        mov di, f4
        mov cx, 37
        rep movsb
        fcb_call 10h, f1
        mov word [f4 + 0Eh], 1
        mov word [f4 + 21h], 0
        mov word [f4 + 23h], 0
        set_dta buf
        fcb_call 21h, f4                ; opened again by its name
        expect_al 0, s_stale
        cmp byte [buf], 'A'
        jne bad
        fcb_call 10h, f4
        expect_al 0, s_stale
        fcb_call 10h, f1                ; closed once only
        expect_al 0FFh, s_stale

; --- finds ------------------------------------------------------------------------------
        mov dx, z_other
        xor cx, cx
        dos 3Ch
        mov bx, ax
        dos 3Eh
        mov dx, z_third
        xor cx, cx
        dos 3Ch
        mov bx, ax
        dos 3Eh
        mov dx, z_lower
        xor cx, cx
        dos 3Ch
        mov bx, ax
        dos 3Eh
        mov dx, z_subdir
        dos 39h
        mov dx, s_setup
        jc bad

        mov word [want], 2              ; ????????TXT: DATA and LOWER
        mov byte [x_attr], 0
        mov si, n_txt
        call count
        mov dx, s_find
        jne bad
        xor bx, bx                      ; the find ran out: 59h says so
        dos 59h
        mov dx, s_exterr_fcb
        cmp ax, 18
        jne bad
        mov word [want], 5              ; every file, no folder
        mov si, n_all
        call count
        mov dx, s_find_all
        jne bad
        mov word [want], 6              ; folders too: SUBDIR, and no "." or ".." in a root
        mov byte [x_attr], 10h
        mov si, n_all
        call count
        mov dx, s_find_dirs
        jne bad
        cmp word [dirs], 1
        jne bad
        mov si, n_lower                 ; a lower-case name found in capitals
        mov di, f5 + 1
        mov cx, 11
        rep movsb
        mov byte [f5], 0
        fcb_call 11h, f5
        expect_al 0, s_find_caps
        cmp byte [buf], 3
        jne bad
        same buf + 1, n_lower_caps, 11
        mov dx, s_find_caps
        jne bad
        fcb_call 12h, f5
        expect_al 0FFh, s_find_caps
        mov si, n_all                   ; the volume label alone
        mov di, xf + 1
        mov cx, 11
        rep movsb
        mov byte [xf], 0
        mov byte [x_attr], 8
        fcb_call 11h, x_fcb
        expect_al 0, s_label
        cmp byte [buf], 0FFh
        jne bad
        same buf + 8, n_label, 11
        mov dx, s_label
        jne bad

; --- rename and delete -------------------------------------------------------------------
        fcb_call 17h, r1                ; ????????DAT -> ????????BAK, both
        expect_al 0, s_rename
        fcb_call 0Fh, f_bak
        expect_al 0, s_rename
        fcb_call 10h, f_bak
        fcb_call 0Fh, f_bak3
        expect_al 0, s_rename
        fcb_call 10h, f_bak3
        fcb_call 17h, r2                ; DATA.TXT -> OTHER.BAK, taken
        expect_al 0FFh, s_rename_taken
        fcb_call 13h, f_delbak          ; both, in one call
        expect_al 0, s_delete
        fcb_call 13h, f_delbak
        expect_al 0FFh, s_delete

; --- TRUENAME, 59h, a handle find in capitals, 69h -----------------------------------
        mov si, t_dots
        mov di, buf
        dos 60h
        mov dx, s_truename
        jc bad
        same buf, t_dots_want, 12
        mov dx, s_truename
        jne bad
        mov si, t_star
        mov di, buf
        dos 60h
        mov dx, s_truename
        jc bad
        same buf, t_star_want, 16
        mov dx, s_truename
        jne bad
        mov si, t_long                  ; a long name before its '*': cut to eight
        mov di, buf
        dos 60h
        mov dx, s_truename
        jc bad
        same buf, t_long_want, 15
        mov dx, s_truename
        jne bad
        mov si, p_nodrive
        mov di, buf
        dos 60h
        mov dx, s_truename
        jnc bad
        cmp ax, 3
        jne bad

        mov dx, z_nope                  ; no match: 59h says "no more files", class 8
        xor cx, cx
        dos 4Eh
        mov dx, s_exterr
        jnc bad
        xor bx, bx
        dos 59h
        mov dx, s_exterr
        cmp ax, 18
        jne bad
        cmp bh, 8
        jne bad

        mov dx, z_lower                 ; 4Eh's name in capitals
        xor cx, cx
        dos 4Eh
        mov dx, s_find_handle
        jc bad
        same buf + 30, z_lower_caps, 10
        mov dx, s_find_handle
        jne bad

        mov ax, 6900h                   ; the volume serial number's block
        xor bx, bx
        mov dx, buf
        int 21h
        mov dx, s_serial
        jc bad
        same buf + 6, n_label, 11
        mov dx, s_serial
        jne bad
        same buf + 11h, n_fat16, 8
        mov dx, s_serial
        jne bad

; --- 26h --------------------------------------------------------------------------------
        mov bx, 1000h                   ; 64 KiB kept, then 16 paragraphs for the new PSP
        dos 4Ah
        mov dx, s_psp
        jc bad
        mov bx, 10h
        dos 48h
        mov dx, s_psp
        jc bad
        mov [psp_seg], ax
        mov dx, ax
        dos 26h
        mov es, [psp_seg]
        mov dx, s_psp
        cmp word [es:0], 20CDh
        jne bad
        mov ax, cs
        cmp [es:16h], ax                ; its parent: the program that made it
        jne bad
        cmp word [es:32h], 20
        jne bad
        cmp word [es:34h], 18h          ; a handle table of its own
        jne bad
        mov ax, es
        cmp [es:36h], ax
        jne bad
        dos 49h
        push cs
        pop es

        mov dx, s_ok
        dos 09h
        mov ax, 4C00h
        int 21h
bad:    push cs
        pop ds
        dos 09h
        mov ax, 4C01h
        int 21h

; Count an extended FCB's finds of the 11-byte pattern at SI with the attributes in x_attr: ZF set when
; [want] were found; [dirs] the folders among them.
count:  mov di, xf + 1
        mov cx, 11
        rep movsb
        mov byte [xf], 0
        mov word [found], 0
        mov word [dirs], 0
        set_dta buf
        fcb_call 11h, x_fcb
.next:  cmp al, 0
        jne .done
        inc word [found]
        test byte [buf + 19], 10h       ; the entry's attributes, past the header and the name
        jz .file
        inc word [dirs]
.file:  fcb_call 12h, x_fcb
        jmp .next
.done:  mov ax, [found]
        cmp ax, [want]
        ret

p_full       db " ;c:data.txt rest", 0
p_wild       db "*.D?T", 0
p_nodrive    db "q:x", 0
p_empty      db 0
p_short      db "ab.c", 0
p_ext        db ".BAS", 0
n_ext        db "        BAS"
n_data       db "DATA    TXT"
n_wild       db "????????D?T"
n_keep       db "KEEPNAMEEXT"
n_short      db "AB      C  "
n_txt        db "????????TXT"
n_all        db "???????????"
n_lower      db "lower   txt"
n_lower_caps db "LOWER   TXT"
n_label      db "TESTDISK   "
n_fat16      db "FAT16   "
abcdefgh     db "ABCDEFGH"
abcdefz      db "ABCDEFZ"
letter_z     db "Z"
z_data       db "DATA.TXT", 0
z_other      db "OTHER.DAT", 0
z_third      db "THIRD.DAT", 0
z_lower      db "lower.txt", 0
z_lower_caps db "LOWER.TXT", 0
z_subdir     db "SUBDIR", 0
z_nope       db "NOPE.*", 0
t_dots       db "subdir\..\data.txt", 0
t_dots_want  db "C:\DATA.TXT", 0
t_star       db "*.*", 0
t_long       db "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA*.TXT", 0
t_long_want  db "C:\AAAAAAAA.TXT", 0
t_star_want  db "C:\????????.???", 0
s_ok         db "FCB OK", 13, 10, "$"
s_parse      db "FCB: 29h parse", 13, 10, "$"
s_parse_wild db "FCB: 29h wildcards", 13, 10, "$"
s_parse_drive db "FCB: 29h no such drive", 13, 10, "$"
s_parse_keep db "FCB: 29h keep bits", 13, 10, "$"
s_create     db "FCB: 16h create", 13, 10, "$"
s_write      db "FCB: 15h write", 13, 10, "$"
s_close      db "FCB: 10h close", 13, 10, "$"
s_open       db "FCB: 0Fh open", 13, 10, "$"
s_seq        db "FCB: 14h read", 13, 10, "$"
s_random     db "FCB: 21h random read", 13, 10, "$"
s_size       db "FCB: 23h size", 13, 10, "$"
s_setrand    db "FCB: 24h random record", 13, 10, "$"
s_block      db "FCB: 27h block read", 13, 10, "$"
s_cut        db "FCB: 28h with no records", 13, 10, "$"
s_rwrite     db "FCB: 22h random write", 13, 10, "$"
s_handle     db "FCB: the bytes through a handle", 13, 10, "$"
s_stale      db "FCB: a copied FCB", 13, 10, "$"
s_setup      db "FCB: the files to find", 13, 10, "$"
s_find       db "FCB: 11h/12h ????????TXT", 13, 10, "$"
s_find_all   db "FCB: 11h/12h every file", 13, 10, "$"
s_find_dirs  db "FCB: 11h/12h with folders", 13, 10, "$"
s_find_caps  db "FCB: 11h in capitals", 13, 10, "$"
s_label      db "FCB: 11h volume label", 13, 10, "$"
s_rename     db "FCB: 17h rename", 13, 10, "$"
s_rename_taken db "FCB: 17h onto a taken name", 13, 10, "$"
s_delete     db "FCB: 13h delete", 13, 10, "$"
s_truename   db "FCB: 60h TRUENAME", 13, 10, "$"
s_exterr     db "FCB: 59h after a find", 13, 10, "$"
s_exterr_fcb db "FCB: 59h after an FCB find", 13, 10, "$"
s_parse_ext  db "FCB: 29h .BAS", 13, 10, "$"
s_find_handle db "FCB: 4Eh in capitals", 13, 10, "$"
s_serial     db "FCB: 69h serial number", 13, 10, "$"
s_psp        db "FCB: 26h new PSP", 13, 10, "$"

f3           db 3, "KEEPNAMEEXT"
             times 37 - 12 db 0
r1           db 0, "????????DAT", 0, 0, 0, 0, 0, "????????BAK"
             times 37 - 28 db 0
r2           db 0, "DATA    TXT", 0, 0, 0, 0, 0, "OTHER   BAK"
             times 37 - 28 db 0
f_bak        db 0, "OTHER   BAK"
             times 37 - 12 db 0
f_bak3       db 0, "THIRD   BAK"
             times 37 - 12 db 0
f_delbak     db 0, "????????BAK"
             times 37 - 12 db 0
x_fcb        db 0FFh, 0, 0, 0, 0, 0
x_attr       db 0
xf           times 37 db 0
f1           times 37 db 0
f2           times 37 db 0
f4           times 37 db 0
f5           times 37 db 0
want         dw 0
found        dw 0
dirs         dw 0
psp_seg      dw 0
buf          times 64 db 0
