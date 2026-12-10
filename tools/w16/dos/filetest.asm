; filetest.com -- DOS's file calls in a DOS program, for tools/hostchecks/dos16_hostcheck.py:
; create TEST.TXT and write to it, dup the handle and write through the copy
; (the two share one position, as DOS's did), close both, open it again and
; read it back, find it with *.TXT, open and find it as "TEST.TXT   " (spaces
; are 8.3's padding), then delete it and find nothing. The
; handles must be small JFT indexes, 5 the first. Then a folder: made, four
; files with no extension and one with, "A1." opened as A1, "A*." finding the
; four alone -- each deleted as it is found, none skipped, as Ultima VII clears
; its saves -- the folder removed and gone; the verify flag set and read; the
; free space's sectors times bytes a positive 16-bit figure. Prints "FILES OK" and ends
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
        mov dx, s_ok
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h
bad:    mov ah, 09h
        int 21h
        mov ax, 4C01h
        int 21h

name     db "TEST.TXT", 0
padded   db "TEST.TXT   ", 0
subdir   db "SUB", 0
names    db "SUB\A1", 0, "SUB\A2", 0, "SUB\A3", 0, "SUB\A4", 0, "SUB\B.TXT", 0, 0
dotted   db "SUB\A1.", 0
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
