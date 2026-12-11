; findpat.com PATTERN -- what a find (INT 21h 4Eh, then 4Fh) of PATTERN returns, for
; tools/hostchecks/dos16_hostcheck.py, files alone (CX 0): each name and its
; attribute byte in hex, a line each, then "end" and the error that ended the
; search (12 no more files, 03 no such folder). How MS-DOS 4.0 matched: a
; pattern without a dot has a blank extension (GETPATH's NAME1), and a device's
; name is found in any folder there is (DEVNAME, Build_device_ent: attribute 40h).
        bits 16
        org 0x100

        mov si, 81h                     ; the tail's first word, 0-ended
.skip:  lodsb
        cmp al, ' '
        je .skip
        lea dx, [si - 1]
.word:  cmp al, ' '
        jbe .cut
        lodsb
        jmp .word
.cut:   mov byte [si - 1], 0
        mov ah, 4Eh
        xor cx, cx
        int 21h
        jc .end
.each:  mov si, 80h + 1Eh               ; the name, in the DTA (PSP:80h)
.ch:    lodsb
        test al, al
        jz .attr
        mov dl, al
        mov ah, 02h
        int 21h
        jmp .ch
.attr:  mov dl, ' '
        mov ah, 02h
        int 21h
        mov al, [80h + 15h]
        call hex2
        call crlf
        mov ah, 4Fh
        int 21h
        jnc .each
.end:   push ax
        mov dx, s_end
        mov ah, 09h
        int 21h
        pop ax
        call hex2
        call crlf
        mov ax, 4C00h
        int 21h

hex2:   push ax                         ; AL in two hex digits
        shr al, 4
        call .dig
        pop ax
        and al, 0Fh
.dig:   add al, '0'
        cmp al, '9'
        jbe .out
        add al, 7
.out:   mov dl, al
        mov ah, 02h
        int 21h
        ret

crlf:   mov dx, s_crlf
        mov ah, 09h
        int 21h
        ret

s_end:  db "end $"
s_crlf: db 13, 10, "$"
