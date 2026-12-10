; findlist.com -- the names a find of *.* returns, one a line, in the order it returns them, for
; tools/hostchecks/dos16_hostcheck.py: a folder's own order, as a FAT directory's slots gave it
; (userland/utils/w16/dosfs16.c). Ends with 0, or 1 when the first find finds nothing.
        bits 16
        org 0x100

        mov ah, 4Eh
        xor cx, cx                      ; files alone
        mov dx, pattern
        int 21h
        jc .none
.each:  mov si, 80h + 1Eh               ; the name, in the DTA DOS gave us (PSP:80h)
.ch:    lodsb
        test al, al
        jz .eol
        mov dl, al
        mov ah, 02h
        int 21h
        jmp .ch
.eol:   mov dx, crlf
        mov ah, 09h
        int 21h
        mov ah, 4Fh
        int 21h
        jnc .each
        mov ax, 4C00h
        int 21h
.none:  mov ax, 4C01h
        int 21h

pattern db "*.*", 0
crlf    db 13, 10, "$"
