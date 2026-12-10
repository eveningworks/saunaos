; romfont.com -- the 8x8 font's first 128 characters at F000:FA6E, where the IBM PC's ROM kept them
; and programs read them without asking INT 10h (Borland's Graph unit draws its digits and
; punctuation from there), for tools/hostchecks/dos16_hostcheck.py: the 1024 bytes there must be the
; ones 1130h BH=03h points at. Prints "ROMFONT OK" and ends with 0, or "ROMFONT DIFFERS" and 1.
        bits 16
        org 0x100

        mov ax, 1130h                   ; ES:BP: the ROM's 8x8 font, characters 0-127
        mov bh, 03h
        int 10h
        mov si, 0FA6Eh
        mov di, bp
        mov ax, 0F000h
        mov ds, ax
        mov cx, 128 * 8 / 2
        cld
        repe cmpsw
        push cs
        pop ds
        jne .bad
        mov dx, m_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h
.bad:   mov dx, m_bad
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

m_ok    db "ROMFONT OK", 13, 10, "$"
m_bad   db "ROMFONT DIFFERS", 13, 10, "$"
