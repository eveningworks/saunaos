; cdro.com -- a CD-ROM drive takes no writes, for tools/hostchecks/dos16_hostcheck.py:
; D: is MSCDEX's drive over a WRITABLE folder (KEEP.TXT holding "keep", and SUB),
; and every call that would change it answers access denied (05h) -- as MSCDEX
; and DOSBox's CD drive do -- while reading still works:
;   - 3Dh read-only opens KEEP.TXT and reads "keep"
;   - 3Dh to write or both, 3Ch, 5Bh, 6Ch, 41h, 56h, 39h, 3Ah and 4301h: CF, 05h
;   - the FCB calls 16h (create), 13h (delete) and 17h (rename): AL FFh
;   - C: still takes a file made and deleted (3Ch, 41h): the refusals are D:'s
; then "CDRO OK" and ends with 0; a step that fails names itself and ends
; with 1. The host check also finds the folder as it was.
        bits 16
        org 0x100

start:  mov sp, stack_top
        mov ax, 3D00h                   ; reading works
        mov dx, n_keep
        int 21h
        mov dx, s_read
        jc bad
        mov bx, ax
        mov ah, 3Fh
        mov cx, 4
        mov dx, buf
        int 21h
        mov dx, s_read
        jc bad
        cmp word [buf], 'ke'
        jne bad
        cmp word [buf + 2], 'ep'
        jne bad
        mov ah, 3Eh
        int 21h

        mov si, calls                   ; each handle call: AX, DX, CX, then the step's name
.call:  lodsw
        test ax, ax
        jz fcbs
        mov bx, ax
        lodsw
        mov dx, ax
        lodsw
        mov cx, ax
        lodsw
        push si
        push ax                         ; the name, for a failure
        mov ax, bx
        mov bx, 2                       ; 6Ch's mode: both
        mov si, dx                      ; 6Ch's name is DS:SI
        push cs
        pop es
        mov di, n_moved                 ; 56h's new name is ES:DI
        cmp ah, 6Ch
        jne .go
        mov dx, 10h                     ; 6Ch: create when not there, fail when there
.go:    int 21h
        pop dx
        jnc bad                         ; it was taken
        cmp ax, 5
        jne bad
        pop si
        jmp .call

fcbs:   mov ah, 16h                     ; FCB create D:NEW.TXT
        mov dx, fcb_new
        int 21h
        mov dx, s_fcb16
        cmp al, 0FFh
        jne bad
        mov ah, 13h                     ; FCB delete D:KEEP.TXT
        mov dx, fcb_keep
        int 21h
        mov dx, s_fcb13
        cmp al, 0FFh
        jne bad
        mov ah, 17h                     ; FCB rename D:KEEP.TXT to MOVED.TXT
        mov dx, fcb_ren
        int 21h
        mov dx, s_fcb17
        cmp al, 0FFh
        jne bad

        mov ah, 3Ch                     ; C: still takes one
        xor cx, cx
        mov dx, n_ctmp
        int 21h
        mov dx, s_cdrive
        jc bad
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov ah, 41h
        mov dx, n_ctmp
        int 21h
        mov dx, s_cdrive
        jc bad

        mov dx, s_ok
        call puts
        mov ax, 4C00h
        int 21h

bad:    call puts
        mov ax, 4C01h
        int 21h

puts:   mov si, dx                      ; the 0-ended string at DS:DX, and a new line
.next:  lodsb
        test al, al
        jz .end
        mov dl, al
        mov ah, 02h
        int 21h
        jmp .next
.end:   mov dl, 13
        mov ah, 02h
        int 21h
        mov dl, 10
        mov ah, 02h
        int 21h
        ret

calls:  dw 3D01h, n_keep, 0, s_open1
        dw 3D02h, n_keep, 0, s_open2
        dw 3C00h, n_new, 0, s_3c
        dw 5B00h, n_new, 0, s_5b
        dw 6C00h, n_new, 0, s_6c
        dw 4100h, n_keep, 0, s_41
        dw 5600h, n_keep, 0, s_56
        dw 3900h, n_dir, 0, s_39
        dw 3A00h, n_sub, 0, s_3a
        dw 4301h, n_keep, 20h, s_43
        dw 0

n_keep: db "D:\KEEP.TXT", 0
n_new:  db "D:\NEW.TXT", 0
n_moved: db "D:\MOVED.TXT", 0
n_dir:  db "D:\NEWDIR", 0
n_sub:  db "D:\SUB", 0
n_ctmp: db "C:\CDRO.TMP", 0
fcb_new: db 4, "NEW     TXT"
        times 25 db 0
fcb_keep: db 4, "KEEP    TXT"
        times 25 db 0
fcb_ren: db 4, "KEEP    TXT", 0, 0, 0, 0, 0, "MOVED   TXT"
        times 9 db 0
s_read: db "FAIL: D:\KEEP.TXT does not read", 0
s_open1: db "FAIL: 3Dh opened a CD's file to write", 0
s_open2: db "FAIL: 3Dh opened a CD's file to read and write", 0
s_3c:   db "FAIL: 3Ch made a file on the CD", 0
s_5b:   db "FAIL: 5Bh made a file on the CD", 0
s_6c:   db "FAIL: 6Ch made a file on the CD", 0
s_41:   db "FAIL: 41h deleted a CD's file", 0
s_56:   db "FAIL: 56h renamed a CD's file", 0
s_39:   db "FAIL: 39h made a folder on the CD", 0
s_3a:   db "FAIL: 3Ah removed a CD's folder", 0
s_43:   db "FAIL: 4301h set a CD's file's attributes", 0
s_fcb16: db "FAIL: FCB 16h made a file on the CD", 0
s_fcb13: db "FAIL: FCB 13h deleted a CD's file", 0
s_fcb17: db "FAIL: FCB 17h renamed a CD's file", 0
s_cdrive: db "FAIL: C: took no file", 0
s_ok:   db "CDRO OK", 0
buf:    times 8 db 0
        align 2
        times 128 dw 0
stack_top:
