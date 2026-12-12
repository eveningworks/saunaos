; devchain.com -- walks DOS's device chain from NUL (INT 21h 52h's list of lists + 22h) for DEVTEST$
; (devtest.sys), prints "DEVCHAIN: " and the command line its INIT kept, then "DEVCHAIN OK" and ends
; with 0 once a byte written at C800:0000 reads back (RAM again after INIT) -- or "DEVCHAIN: no
; DEVTEST$" and 1. For tools/hostchecks/dos16_hostcheck.py.
        bits 16
        org 100h

        mov ah, 52h
        int 21h
        add bx, 22h                     ; NUL's header
        mov cx, 64
.next:  push cx
        mov si, name
        lea di, [bx + 10]
        mov cx, 8
        repe cmpsb
        pop cx
        je .found
        cmp word [es:bx], 0FFFFh
        je .none
        les bx, [es:bx]
        loop .next
.none:  mov dx, s_none
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h
.found: mov dx, s_pre
        mov ah, 9
        int 21h
        lea si, [bx + 12h]
.out:   mov dl, [es:si]
        test dl, dl
        jz .done
        mov ah, 2
        int 21h
        inc si
        jmp .out
.done:  mov ax, 0C800h                  ; upper memory is RAM again once INIT is over
        mov es, ax
        mov byte [es:0], 5Ah
        cmp byte [es:0], 5Ah
        jne .none
        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

name    db "DEVTEST$"
s_pre   db "DEVCHAIN: $"
s_ok    db 13, 10, "DEVCHAIN OK", 13, 10, "$"
s_none  db "DEVCHAIN: no DEVTEST$"
        db 13, 10, "$"
