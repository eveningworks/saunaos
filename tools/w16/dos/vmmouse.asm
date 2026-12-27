; vmmouse.com -- the mouse of a DOS virtual machine under Windows 3.11's enhanced mode, for
; tools/hostchecks/dos16_hostcheck.py's local wfw_mouse(). Row 0, kept up to date:
;   VM 0002 X 0123 Y 0045 B 0000 P 0001 H 0007 E 0003
; its virtual machine's ID, 03h's position and buttons, the left presses (05h) added up, how often its
; own 0Ch handler ran and the last condition it heard. A tail of N narrows its ranges to 0-319, 0-99,
; so two of them hold different ones. A tail of G shows mode 12h's arrow and then draws nothing at all:
; what is on the screen after a while in a window is the driver's doing. Esc ends it.
        bits 16
        org 0x100

        mov al, [82h]
        or al, 20h
        mov [tail], al
        mov ax, 1683h
        int 2Fh
        mov [vals], bx
        xor ax, ax
        int 33h
        cmp ax, 0FFFFh
        jne done
        cmp byte [tail], 'g'
        jne .text
        mov ax, 12h
        int 10h
        xor ax, ax
        int 33h
        mov ax, 1
        int 33h
.wait:  mov ax, 1680h
        int 2Fh
        mov ah, 1
        int 16h
        jz .wait
        xor ah, ah
        int 16h
        cmp al, 27
        jne .wait
        jmp done
.text:  cmp byte [tail], 'n'
        jne wide
        mov ax, 7
        xor cx, cx
        mov dx, 319
        int 33h
        mov ax, 8
        xor cx, cx
        mov dx, 99
        int 33h
wide:   mov ax, 0Ch
        mov cx, 7Fh
        mov dx, heard
        push cs
        pop es
        int 33h
        mov ax, 1
        int 33h
again:  mov ax, 3
        int 33h
        mov [vals+2], cx
        mov [vals+4], dx
        mov [vals+6], bx
        mov ax, 5
        xor bx, bx
        int 33h
        add [vals+8], bx
        mov di, line
        mov si, vals
        mov cx, 7
.v:     add di, 3
        lodsw
        call hex
        loop .v
        mov ax, 0B800h
        mov es, ax
        xor di, di
        mov si, line
        mov cx, LEN
        mov ah, 7
.p:     lodsb
        stosw
        loop .p
        mov ah, 1
        int 16h
        jz .i
        xor ah, ah
        int 16h
        cmp al, 27
        je done
.i:     mov ax, 1680h
        int 2Fh
        jmp again
done:   mov ax, 4C00h
        int 21h

heard:  inc word [cs:vals+10]
        mov [cs:vals+12], ax
        retf

hex:    push cx
        mov cx, 4
.l:     rol ax, 4
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .s
        add al, 7
.s:     mov [di], al
        inc di
        pop ax
        loop .l
        pop cx
        ret

line    db 'VM 0000 X 0000 Y 0000 B 0000 P 0000 H 0000 E 0000'
LEN     equ $ - line
tail    db 0
vals    times 7 dw 0
