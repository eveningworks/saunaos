; vmecho.com -- a DOS program in a virtual machine of its own under Windows 3.11's enhanced mode, for
; tools/hostchecks/dos16_hostcheck.py's local wfw_real() (`WIN C:\VMECHO.COM`): prints the virtual
; machine's ID (INT 2Fh 1683h; the system VM is 1, so 2 or more is its own -- with no Windows, BX is
; left as the PSP), then echoes each key it reads until Esc. Every key, not only the first, must arrive:
; the BIOS's keyboard interrupt reads port 60h and sends the EOI with its own IN and OUT, which VKD and
; VPICD trap (bios16.c).
        bits 16
        org 0x100

        mov ah, 62h
        int 21h
        mov ax, 1683h
        int 2Fh
        mov ah, 9
        mov dx, s_vm
        int 21h
        mov ax, bx
        call hex
        mov ah, 9
        mov dx, crlf
        int 21h
again:  mov ah, 1
        int 21h
        cmp al, 27
        jne again
        mov ax, 4C00h
        int 21h

hex:    mov cx, 4
.l:     rol ax, 4
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .p
        add al, 7
.p:     mov dl, al
        mov ah, 2
        int 21h
        pop ax
        loop .l
        ret

s_vm    db 'VM $'
crlf    db 13, 10, '$'
