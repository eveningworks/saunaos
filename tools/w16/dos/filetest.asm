; filetest.com -- DOS's file calls in a DOS program, for tools/hostchecks/dos16_hostcheck.py:
; create TEST.TXT and write to it, dup the handle and write through the copy
; (the two share one position, as DOS's did), close both, open it again and
; read it back, find it with *.TXT, open and find it as "TEST.TXT   " (spaces
; are 8.3's padding), then delete it and find nothing. The
; handles must be small JFT indexes, 5 the first. Then a folder: made, four
; files with no extension and one with, "A1." opened as A1, "A*." finding the
; four alone -- each deleted as it is found, none skipped, as Ultima VII clears
; its saves -- the folder removed and gone; the verify flag set and read; the
; free space's sectors times bytes a positive 16-bit figure. Then what DJGPP's libc asks: 71A0h
; answers "no long names" (7100h, carry), 5Bh creates only a new file, 6Ch opens, replaces and
; creates as DX says and says which in CX, 68h commits an open handle and refuses a closed one, a
; find takes '/' between folders, and NUL with a drive and an extension (C:\NUL.TXT) opens the device,
; which IOCTL says is one and which takes a write. 02h and 09h write to standard output: with
; handle 1 made a file's (45h, 46h), their characters are that file's, not the screen's -- as an
; installer quietens the UNPACK it runs with NUL there. A write and a read whose buffer crosses a
; segment's end move every byte, the part past it in the next 64K. A name past 8.3 is cut: LONGNAMES.TEXT
; opens and finds LONGNAME.TEX (Redguard), and creating it leaves that file's bytes alone. Prints "FILES OK" and ends
; with 0, or names the step that failed and ends with 1. Runs in a folder of
; its own (the host check gives it one as C:).
        bits 16
        org 0x100

        mov ah, 3Ch                     ; create
        xor cx, cx
        mov dx, name
        int 21h
        mov dx, s_create
        jc bad
        cmp ax, 5                       ; the first free JFT entry
        jne bad
        mov [h], ax
        mov bx, ax                      ; "ab" through it
        mov ah, 40h
        mov cx, 2
        mov dx, ab
        int 21h
        mov dx, s_write
        jc bad
        mov ah, 45h                     ; dup: a second handle on the same file
        mov bx, [h]
        int 21h
        mov dx, s_dup
        jc bad
        cmp ax, 6
        jne bad
        mov [h2], ax
        mov bx, ax                      ; "cd" through the copy: after "ab", the position being one
        mov ah, 40h
        mov cx, 2
        mov dx, cd
        int 21h
        mov dx, s_write
        jc bad
        mov ah, 3Eh
        mov bx, [h]
        int 21h
        mov ah, 3Eh
        mov bx, [h2]
        int 21h
        mov dx, s_close
        jc bad

        mov ax, 3D00h                   ; open it again, read it all
        mov dx, name
        int 21h
        mov dx, s_open
        jc bad
        mov bx, ax
        mov ah, 3Fh
        mov cx, 16
        mov dx, buf
        int 21h
        mov dx, s_read
        jc bad
        cmp ax, 4
        jne bad
        cmp word [buf], "ab"
        jne bad
        cmp word [buf + 2], "cd"
        jne bad
        mov ah, 3Eh
        int 21h

        mov ah, 4Eh                     ; find it, in the DTA DOS gave us (PSP:80h)
        xor cx, cx
        mov dx, pattern
        int 21h
        mov dx, s_find
        jc bad
        cmp word [80h + 1Ah], 4         ; its size
        jne bad
        cmp word [80h + 1Eh], "TE"      ; and its name, as it was created
        jne bad
        mov ax, 3D00h                   ; "TEST.TXT   ": trailing spaces are 8.3's padding (Comanche)
        mov dx, padded
        int 21h
        mov dx, s_pad
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 4Eh                     ; and a pattern padded so finds it
        xor cx, cx
        mov dx, padded
        int 21h
        jc bad

        mov ah, 41h                     ; delete it: then nothing to find
        mov dx, name
        int 21h
        mov dx, s_delete
        jc bad
        mov ah, 4Eh
        xor cx, cx
        mov dx, pattern
        int 21h
        jnc bad
        cmp ax, 18                      ; no more files
        jne bad
        mov ah, 4Eh                     ; the volume-label bit among others: the label only where the
        mov cx, 3Fh                     ; pattern names it, so a deleted file stays gone (Jazz's HELPME)
        mov dx, name
        int 21h
        mov dx, s_label
        jnc bad

        mov ah, 39h                     ; a folder, four files with no extension and one with
        mov dx, subdir
        int 21h
        mov dx, s_mkdir
        jc bad
        mov si, names
.mk:    cmp byte [si], 0
        je .made
        mov dx, si
        mov ah, 3Ch
        xor cx, cx
        int 21h
        mov dx, s_mkdir
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
.skip:  lodsb
        test al, al
        jnz .skip
        jmp .mk
.made:  mov ax, 3D00h                   ; "A1." is A1: an empty extension
        mov dx, dotted
        int 21h
        mov dx, s_dot
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h

        mov ax, 3D00h                   ; "A1  ": padding short of 8.3, which no cut takes away
        mov dx, shortpad
        int 21h
        mov dx, s_pad
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 4Eh
        xor cx, cx
        mov dx, shortpad
        int 21h
        mov dx, s_pad
        jc bad

        mov word [found], 0             ; "A*." finds the four alone; each deleted as it is found
        mov ah, 4Eh
        xor cx, cx
        mov dx, noext
        int 21h
        mov dx, s_noext
        jc bad
.each:  inc word [found]
        mov si, 80h + 1Eh               ; SUB\ and the name found
        mov di, path + 4
.cp:    lodsb
        stosb
        test al, al
        jnz .cp
        mov ah, 41h
        mov dx, path
        int 21h
        mov dx, s_skip
        jc bad
        mov ah, 4Fh
        int 21h
        jnc .each
        cmp word [found], 4
        jne bad
        mov ah, 41h                     ; the one with an extension, left by the pattern
        mov dx, withext
        int 21h
        mov dx, s_noext
        jc bad
        mov ah, 3Ah                     ; the folder, empty now: removed, and gone
        mov dx, subdir
        int 21h
        mov dx, s_rmdir
        jc bad
        mov ah, 3Bh
        mov dx, subdir
        int 21h
        jnc bad

        mov dx, s_verify                ; verify on, read back; off, read back
        mov ax, 2E01h
        int 21h
        mov ah, 54h
        int 21h
        cmp al, 1
        jne bad
        mov ax, 2E00h
        int 21h
        mov ah, 54h
        int 21h
        cmp al, 0
        jne bad

        mov dx, s_free                  ; free space: sectors x bytes a positive 16-bit figure
        mov ah, 36h
        mov dl, 0
        int 21h
        cmp ax, 0FFFFh
        je bad
        mul cx
        test dx, dx
        jnz .bigfree
        test ax, ax
        js .bigfree
        jmp .freeok
.bigfree:
        mov dx, s_free
        jmp bad
.freeok:
        mov dx, s_lfn                   ; Windows 95's long names: not here
        mov ax, 71A0h
        stc
        int 21h
        jnc bad
        cmp ax, 7100h
        jne bad

        mov dx, s_new                   ; 5Bh: a new file, then refused for one that exists
        mov ah, 5Bh
        xor cx, cx
        mov dx, newname
        int 21h
        mov dx, s_new
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 5Bh
        xor cx, cx
        mov dx, newname
        int 21h
        mov dx, s_new
        jnc bad
        cmp ax, 50h
        jne bad

        mov dx, s_ext                   ; 6Ch: open what exists (1), replace it (3), create it (2)
        mov ax, 6C00h
        mov bx, 2
        xor cx, cx
        mov dx, 01h
        mov si, newname
        int 21h
        mov dx, s_ext
        jc bad
        cmp cx, 1
        jne bad
        mov bx, ax
        mov dx, s_commit                ; 68h on the open handle
        mov ah, 68h
        int 21h
        jc bad
        mov ah, 3Eh
        int 21h
        mov ah, 68h                     ; ...and on it closed
        int 21h
        jnc bad
        cmp ax, 6
        jne bad
        mov dx, s_ext
        mov ax, 6C00h
        mov bx, 2
        xor cx, cx
        mov dx, 12h
        mov si, newname
        int 21h
        mov dx, s_ext
        jc bad
        cmp cx, 3
        jne bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 41h
        mov dx, newname
        int 21h
        mov dx, s_ext
        mov ax, 6C00h                   ; gone, and DX says fail: error 2
        mov bx, 2
        xor cx, cx
        mov dx, 01h
        mov si, newname
        int 21h
        mov dx, s_ext
        jnc bad
        cmp ax, 2
        jne bad
        mov ax, 6C00h
        mov bx, 2
        xor cx, cx
        mov dx, 10h
        mov si, newname
        int 21h
        mov dx, s_ext
        jc bad
        cmp cx, 2
        jne bad
        mov bx, ax
        mov ah, 3Eh
        int 21h

        mov ah, 39h                     ; a find through '/': SUB/NEW.TXT
        mov dx, subdir
        int 21h
        mov ah, 56h
        mov dx, newname
        push ds
        pop es
        mov di, subnew
        int 21h
        mov dx, s_slash
        jc bad
        mov ah, 4Eh
        xor cx, cx
        mov dx, slashed
        int 21h
        mov dx, s_slash
        jc bad
        mov ah, 3Ch                     ; a rename onto a name that is taken: error 5
        xor cx, cx
        mov dx, newname
        int 21h
        mov dx, s_taken
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 56h
        mov dx, newname
        mov di, subnew
        int 21h
        mov dx, s_taken
        jnc bad
        cmp ax, 5
        jne bad
        mov ah, 41h                     ; ...and it is still under its own
        mov dx, newname
        int 21h
        mov dx, s_taken
        jc bad
        mov ah, 41h
        mov dx, subnew
        int 21h
        mov ah, 3Ah
        mov dx, subdir
        int 21h

        mov dx, s_nul                   ; C:\NUL.TXT: the NUL device, not a file
        mov ax, 3D01h
        mov dx, nulname
        int 21h
        mov dx, s_nul
        jc bad
        mov bx, ax
        mov ax, 4400h
        int 21h
        test dl, 80h                    ; a character device
        mov dx, s_nul
        jz bad
        mov ah, 40h
        mov cx, 2
        mov dx, ab
        int 21h
        mov dx, s_nul
        jc bad
        cmp ax, 2
        jne bad
        mov ah, 3Eh
        int 21h

        mov dx, s_stdout                ; standard output a file: 09h's and 02h's characters land in it
        mov ah, 3Ch
        xor cx, cx
        mov dx, outname
        int 21h
        mov dx, s_stdout
        jc bad
        mov [h], ax
        mov ah, 45h                     ; the screen's handle 1, kept
        mov bx, 1
        int 21h
        jc bad
        mov [h2], ax
        mov ah, 46h                     ; handle 1 the file's
        mov bx, [h]
        mov cx, 1
        int 21h
        jc bad
        mov dx, xy
        mov ah, 09h
        int 21h
        mov dl, 'Z'
        mov ah, 02h
        int 21h
        mov ah, 46h                     ; the screen's back
        mov bx, [h2]
        mov cx, 1
        int 21h
        mov ah, 3Eh
        mov bx, [h2]
        int 21h
        mov ah, 3Eh
        mov bx, [h]
        int 21h
        mov ax, 3D00h
        mov dx, outname
        int 21h
        mov dx, s_stdout
        jc bad
        mov bx, ax
        mov ah, 3Fh
        mov cx, 8
        mov dx, buf
        int 21h
        push ax
        mov ah, 3Eh
        int 21h
        pop ax
        mov dx, s_stdout
        cmp ax, 3
        jne bad
        cmp word [buf], 'XY'
        jne bad
        cmp byte [buf + 2], 'Z'
        jne bad
        mov ah, 41h
        mov dx, outname
        int 21h

        ; A buffer across a segment's end: 100h bytes at (CS+1000h):FF80, the last 80h of them
        ; in the next 64K. DOS writes and reads them all, straight on in memory (Align_Buffer).
        ; ES:0 is the same memory by its own paragraph, to fill and compare it.
        mov ax, cs
        add ax, 1FF8h
        mov es, ax
        xor di, di
        xor al, al
        mov cx, 100h
.fill:  stosb                           ; 0, 1, ... FFh
        inc al
        loop .fill
        mov ah, 3Ch
        xor cx, cx
        mov dx, wrapname
        int 21h
        mov dx, s_wrap
        jc bad
        mov [h], ax
        call wrapio_write
        mov dx, s_wrap
        jc bad
        cmp ax, 100h
        jne bad
        mov ah, 3Eh
        mov bx, [h]
        int 21h
        xor di, di                      ; cleared, so the read must bring every byte back
        xor al, al
        mov cx, 100h
        rep stosb
        mov ax, 3D00h
        mov dx, wrapname
        int 21h
        mov dx, s_wrap
        jc bad
        mov [h], ax
        call wrapio_read
        mov dx, s_wrap
        jc bad
        cmp ax, 100h
        jne bad
        mov ah, 3Eh
        mov bx, [h]
        int 21h
        xor di, di
        xor al, al
        mov cx, 100h
.check: cmp [es:di], al
        jne bad
        inc di
        inc al
        loop .check
        mov ah, 41h
        mov dx, wrapname
        int 21h

        mov ah, 3Ch                     ; LONGNAME.TEX, two bytes in it
        xor cx, cx
        mov dx, shortnm
        int 21h
        mov dx, s_long
        jc bad
        mov [h], ax
        mov bx, ax
        mov ah, 40h
        mov cx, 2
        mov dx, ab
        int 21h
        mov ah, 3Eh
        mov bx, [h]
        int 21h
        mov ax, 3D00h                   ; opened by a name past 8.3
        mov dx, longnm
        int 21h
        mov dx, s_long
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 4Eh                     ; and found by it, and by a long extension alone
        xor cx, cx
        mov dx, longnm
        int 21h
        mov dx, s_lfind
        jc bad
        mov ah, 4Eh
        xor cx, cx
        mov dx, longext
        int 21h
        mov dx, s_lfind
        jc bad
        mov ah, 3Ch                     ; created by it: the short one keeps its two bytes
        xor cx, cx
        mov dx, longnm
        int 21h
        mov dx, s_lnew
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 4Eh
        xor cx, cx
        mov dx, shortnm
        int 21h
        mov dx, s_lnew
        jc bad
        cmp word [80h + 1Ah], 2
        jne bad
        mov ah, 41h
        mov dx, longnm
        int 21h
        mov ah, 41h
        mov dx, shortnm
        int 21h

        mov dx, s_ok
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h
bad:    mov ah, 09h
        int 21h
        mov ax, 4C01h
        int 21h

; 40h or 3Fh on [h], 100h bytes at (CS+1000h):FF80; DS back as it was, CF and AX DOS's.
wrapio_write:
        mov ah, 40h
        jmp wrapio
wrapio_read:
        mov ah, 3Fh
wrapio: mov bx, [h]
        push ds
        mov cx, cs
        add cx, 1000h
        mov ds, cx
        mov cx, 100h
        mov dx, 0FF80h
        int 21h
        pop ds
        ret

name     db "TEST.TXT", 0
padded   db "TEST.TXT   ", 0
subdir   db "SUB", 0
names    db "SUB\A1", 0, "SUB\A2", 0, "SUB\A3", 0, "SUB\A4", 0, "SUB\B.TXT", 0, 0
dotted   db "SUB\A1.", 0
shortpad db "SUB\A1  ", 0
noext    db "SUB\A*.", 0
withext  db "SUB\B.TXT", 0
path     db "SUB\", 0
         times 16 db 0
found    dw 0
s_mkdir  db "FILES: a folder and its files", 13, 10, "$"
s_pad    db "FILES: a name padded with spaces", 13, 10, "$"
s_dot    db "FILES: a name with a trailing dot", 13, 10, "$"
s_noext  db "FILES: *. finds the names with no extension", 13, 10, "$"
s_skip   db "FILES: deleting as it finds", 13, 10, "$"
s_rmdir  db "FILES: remove the folder", 13, 10, "$"
s_verify db "FILES: verify flag", 13, 10, "$"
s_free   db "FILES: free space", 13, 10, "$"
pattern  db "*.TXT", 0
ab       db "ab"
cd       db "cd"
s_ok     db "FILES OK", 13, 10, "$"
newname  db "NEW.TXT", 0
subnew   db "SUB\NEW.TXT", 0
slashed  db "SUB/NEW.TXT", 0
nulname  db "C:\NUL.TXT", 0
outname  db "STDOUT.TXT", 0
xy       db "XY$"
wrapname db "WRAP.BIN", 0
shortnm  db "LONGNAME.TEX", 0
longext  db "LONG*.TEXT", 0
longnm   db "LONGNAMES.TEXT", 0
s_long   db "FILES: a name past 8.3 opens its cut", 13, 10, "$"
s_lfind  db "FILES: a pattern past 8.3 finds its cut", 13, 10, "$"
s_lnew   db "FILES: creating a name past 8.3 leaves its cut alone", 13, 10, "$"
s_wrap   db "FILES: a buffer across a segment's end moves whole", 13, 10, "$"
s_stdout db "FILES: 02h and 09h write to standard output", 13, 10, "$"
s_nul    db "FILES: C:\NUL.TXT opens the NUL device", 13, 10, "$"
s_lfn    db "FILES: 71A0h answers no long names", 13, 10, "$"
s_new    db "FILES: 5Bh creates a new file alone", 13, 10, "$"
s_ext    db "FILES: 6Ch's actions", 13, 10, "$"
s_commit db "FILES: 68h commits an open handle alone", 13, 10, "$"
s_slash  db "FILES: a find through '/'", 13, 10, "$"
s_taken  db "FILES: a rename onto a name that is taken is refused", 13, 10, "$"
s_create db "FILES: create", 13, 10, "$"
s_write  db "FILES: write", 13, 10, "$"
s_dup    db "FILES: dup", 13, 10, "$"
s_close  db "FILES: close", 13, 10, "$"
s_open   db "FILES: open", 13, 10, "$"
s_read   db "FILES: read back", 13, 10, "$"
s_find   db "FILES: find", 13, 10, "$"
s_delete db "FILES: delete", 13, 10, "$"
s_label  db "FILES: attribute 3Fh finds the volume label for any name", 13, 10, "$"
h        dw 0
h2       dw 0
buf      times 16 db 0
