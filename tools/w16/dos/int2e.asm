; int2e.com -- hands COMMAND.COM two lines through INT 2Eh, for
; tools/hostchecks/dos16_hostcheck.py: a SET (which must reach the first shell's
; environment, not this program's copy of it) and a program, child.com, which
; must find GREET set in the environment it was given -- then says it is back.
        bits 16
        org 0x100

        mov sp, 0x0FFE                  ; 4 KiB kept, the rest freed: a .COM owns all memory
        mov bx, 0x1000 / 16             ; otherwise, and EXEC would find none
        mov ah, 4Ah
        int 21h
        mov si, l1
        int 0x2E
        mov si, l2
        int 0x2E
        mov dx, msg
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h

l1:     db l1e - l1 - 1, 'set greet=master'
l1e:    db 13
l2:     db l2e - l2 - 1, 'child via2e'
l2e:    db 13
msg:    db 'back in the program', 13, 10, '$'
