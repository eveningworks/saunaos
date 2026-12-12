; devloop.com -- a device's window stored to and loaded from in a hot loop (jit16_x86.c's
; window_callout()), for tools/hostchecks/dos16_hostcheck.py: Mode X's planar VGA (the window
; vgacard16.c opens), every plane written at once 4000 times with a byte that moves on, then plane 2
; read back 4000 times through the read map. The host check runs it translated and interpreted: the
; same sum, and translated, the stores and loads called out from inside their blocks. Prints
; "DEVLOOP xxxx" (the sum, hex) in text mode and ends with 0.
        bits 16
        org 0x100

N equ 4000

start:  mov ax, 0013h
        int 10h
        mov dx, 3C4h
        mov ax, 0604h                   ; chain 4 off: Mode X, the planar window
        out dx, ax
        mov ax, 0F02h                   ; map mask: every plane
        out dx, ax
        mov ax, 0A000h
        mov ds, ax
        xor di, di
        mov al, 7
        mov cx, N
.st:    mov [di], al                    ; the window's store
        add al, 3
        inc di
        and di, 0FFFh
        loop .st

        mov dx, 3CEh
        mov ax, 0204h                   ; read map: plane 2
        out dx, ax
        xor di, di
        xor bx, bx
        xor ax, ax
        mov cx, N
.ld:    mov al, [di]                    ; the window's load
        add bx, ax
        inc di
        and di, 0FFFh
        loop .ld

        push cs
        pop ds
        mov [sum], bx
        mov ax, 0003h
        int 10h
        mov ah, 9
        mov dx, s_head
        int 21h
        mov bx, [sum]
        mov cx, 4
.hx:    rol bx, 4
        mov dl, bl
        and dl, 0Fh
        add dl, '0'
        cmp dl, '9'
        jbe .pr
        add dl, 'A' - '0' - 10
.pr:    mov ah, 2
        int 21h
        loop .hx
        mov ax, 4C00h
        int 21h

sum     dw 0
s_head  db "DEVLOOP $"
