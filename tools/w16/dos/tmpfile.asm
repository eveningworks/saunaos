; tmpfile.com -- INT 21h 5Ah, create a unique file, as MS-DOS 4.0's FILE.ASM
; ($CreateTempFile) has it, for tools/hostchecks/dos16_hostcheck.py:
;   - "SUB" (made here) gets a '\' and 8 uppercase hex digits appended, NUL-ended;
;     AX is a handle that writes, and the name it left opens, reads it back and
;     deletes
;   - "SUB\" gets no second '\'; asked twice while the first file is still
;     there, the second name differs from the first (the clock stands still
;     inside the calls, so a taken name tries the next)
;   - CX with the volume-label bit is refused: CF, 05h
; then "TMPF OK" and ends with 0; a step that fails names itself and ends with 1.
        bits 16
        org 0x100

start:  mov sp, stack_top
        mov ah, 39h                     ; SUB, for the files
        mov dx, n_sub
        int 21h

        mov dx, p1                      ; "SUB": a '\' added
        mov si, p1 + 3
        call make
        mov dx, s_sep
        cmp byte [p1 + 3], '\'
        jne bad
        mov si, p1 + 4
        call hex8
        mov bx, [handle]                ; it writes, its name opens and reads it back
        mov ah, 40h
        mov cx, 2
        mov dx, data
        int 21h
        mov dx, s_write
        jc bad
        mov ah, 3Eh
        int 21h
        mov ax, 3D00h
        mov dx, p1
        int 21h
        mov dx, s_open
        jc bad
        mov bx, ax
        mov ah, 3Fh
        mov cx, 2
        mov dx, buf
        int 21h
        mov dx, s_open
        jc bad
        cmp word [buf], 'ok'
        jne bad
        mov ah, 3Eh
        int 21h
        mov ah, 41h
        mov dx, p1
        int 21h
        mov dx, s_del
        jc bad

        mov dx, p2                      ; "SUB\": nothing added before the name
        call make
        mov si, p2 + 4
        call hex8
        mov bx, [handle]
        mov ah, 3Eh
        int 21h
        mov dx, p3                      ; again, the first still there: another name
        call make
        mov si, p3 + 4
        call hex8
        mov bx, [handle]
        mov ah, 3Eh
        int 21h
        mov si, p2 + 4
        mov di, p3 + 4
        mov cx, 8
        repe cmpsb
        mov dx, s_unique
        je bad

        mov ah, 5Ah                     ; a volume label: refused
        mov cx, 08h
        mov dx, p4
        int 21h
        mov dx, s_attr
        jnc bad
        cmp ax, 5
        jne bad

        mov ah, 9
        mov dx, s_ok
        int 21h
        mov ax, 4C00h
        int 21h

; 5Ah on DS:DX, CX 0: the handle kept, a failure named
make:   mov ah, 5Ah
        xor cx, cx
        int 21h
        mov dx, s_make
        jc bad
        mov [handle], ax
        ret

; SI's 8 bytes are 0-9 or A-F, then a NUL
hex8:   mov cx, 8
        mov dx, s_name
.l:     lodsb
        cmp al, '0'
        jb bad
        cmp al, '9'
        jbe .n
        cmp al, 'A'
        jb bad
        cmp al, 'F'
        ja bad
.n:     loop .l
        cmp byte [si], 0
        jne bad
        ret

bad:    mov ah, 9                       ; DX names the step
        int 21h
        mov ax, 4C01h
        int 21h

n_sub   db "SUB", 0
p1      db "SUB", 0
        times 16 db 0
p2      db "SUB\", 0
        times 16 db 0
p3      db "SUB\", 0
        times 16 db 0
p4      db "SUB\", 0
        times 16 db 0
data    db "ok"
handle  dw 0
buf     dw 0
s_make  db "5Ah failed$"
s_sep   db "no '\' added$"
s_name  db "not 8 hex digits$"
s_write db "the handle does not write$"
s_open  db "the name does not open$"
s_del   db "the name does not delete$"
s_unique db "the same name twice$"
s_attr  db "a volume label taken$"
s_ok    db "TMPF OK", 13, 10, "$"
        align 2
        times 128 db 0
stack_top:
