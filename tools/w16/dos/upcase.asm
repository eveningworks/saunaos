; upcase.com -- a filter, for tools/hostchecks/dos16_hostcheck.py's pipes: reads
; standard input to its end and writes it to standard output with a-z in upper
; case, as MS-DOS's MORE and SORT read handle 0. Ends with 0.
        bits 16
        org 0x100

.read:  mov ah, 3Fh
        xor bx, bx
        mov cx, 128
        mov dx, buf
        int 21h
        jc .end
        test ax, ax
        jz .end
        mov cx, ax
        mov bp, ax                      ; the count, kept past the loop's AL
        mov si, buf
.up:    mov al, [si]
        cmp al, 'a'
        jb .keep
        cmp al, 'z'
        ja .keep
        sub byte [si], 32
.keep:  inc si
        loop .up
        mov cx, bp
        mov ah, 40h
        mov bx, 1
        mov dx, buf
        int 21h
        jmp .read
.end:   mov ax, 4C00h
        int 21h

buf     times 128 db 0
