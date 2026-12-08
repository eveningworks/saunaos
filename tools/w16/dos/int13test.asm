; int13test.com -- drive A:'s disk BIOS over a floppy image (bios16.c's floppy13()), for
; tools/hostchecks/dos16_hostcheck.py, which makes the 1.44 MB image: its boot sector's OEM name
; "SAUNAFD ", its last sector starting "LASTSECT". The drive's type and parameters, the diskette
; parameter table INT 1Eh points at, the first and the last sector by cylinder, head and sector, a
; write refused write-protected, a sector past the track not found and the status saying so, the
; equipment word's floppy, and DOS's IOCTL calling A: removable. Prints "INT13 OK" and ends with 0, or
; ends with the number of the check that failed.
        bits 16
        org 0x100

start:  mov ax, 1500h                   ; 1: a floppy drive with a change line
        xor dx, dx
        int 13h
        mov al, 1
        jc fail
        cmp ah, 02h
        jne fail

        mov ah, 08h                     ; 2: 80 cylinders, 2 heads, 18 sectors, a 1.44 MB drive, one of them
        xor dx, dx
        int 13h
        mov al, 2
        jc fail
        cmp cx, 4F12h
        jne fail
        cmp dx, 0101h
        jne fail
        cmp bl, 4
        jne fail
        cmp byte [es:di + 4], 18        ; the table's sectors a track
        jne fail
        push ds
        xor ax, ax
        mov ds, ax
        mov ax, [1Eh * 4]               ; INT 1Eh is the same table
        mov bx, [1Eh * 4 + 2]
        pop ds
        mov cx, es
        cmp ax, di
        jne .t2
        cmp bx, cx
        je .t3
.t2:    mov al, 2
        jmp fail

.t3:    push cs
        pop es
        mov ax, 0201h                   ; 3: C0 H0 S1, the boot sector
        mov cx, 0001h
        xor dx, dx
        mov bx, buf
        int 13h
        mov bl, 3
        jc failbl
        cmp ax, 0001h
        jne failbl
        mov si, buf + 3
        mov di, oem
        mov cx, 8
        repe cmpsb
        jne failbl

        mov ax, 0201h                   ; 4: C79 H1 S18, the last sector
        mov cx, 4F12h
        mov dx, 0100h
        mov bx, buf
        int 13h
        mov bl, 4
        jc failbl
        mov si, buf
        mov di, last
        mov cx, 8
        repe cmpsb
        jne failbl

        mov ax, 0301h                   ; 5: a write, refused: write-protected
        mov cx, 0001h
        xor dx, dx
        mov bx, buf
        int 13h
        mov bl, 5
        jnc failbl
        cmp ah, 03h
        jne failbl

        mov ax, 0201h                   ; 6: sector 19 of an 18-sector track: not found
        mov cx, 0013h
        xor dx, dx
        mov bx, buf
        int 13h
        mov bl, 6
        jnc failbl
        cmp ah, 04h
        jne failbl

        mov ah, 01h                     ; 7: the last status says so
        xor dx, dx
        int 13h
        mov bl, 7
        cmp ah, 04h
        jne failbl

        int 11h                         ; 8: the equipment word has a floppy drive
        mov bl, 8
        test al, 1
        jz failbl

        mov ax, 4408h                   ; 9: DOS calls A: removable
        mov bl, 1
        int 21h
        mov bl, 9
        jc failbl
        test ax, ax
        jnz failbl

        mov dx, m_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

failbl: mov al, bl
fail:   mov ah, 4Ch
        int 21h

m_ok    db "INT13 OK", 13, 10, "$"
oem     db "SAUNAFD "
last    db "LASTSECT"
buf     times 512 db 0
