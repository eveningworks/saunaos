; filetest.com -- DOS's file calls in a DOS program, for tools/hostchecks/dos16_hostcheck.py:
; create TEST.TXT and write to it, dup the handle and write through the copy
; (the two share one position, as DOS's did), close both, open it again and
; read it back, find it with *.TXT, then delete it and find nothing. The
; handles must be small JFT indexes, 5 the first. Prints "FILES OK" and ends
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
h        dw 0
h2       dw 0
buf      times 16 db 0
