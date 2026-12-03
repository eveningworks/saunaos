; vgademo.asm -- the VGA in w16's DOS window (docs/design/dos-design.md, stage 2): mode 13h's
; 256-colour palette as a 16x16 grid, a key, mode 12h's 16 colours as bars drawn through the
; latches (write mode 2), a key, then back to text. Run: w16 /usr/share/w16/dos/vgademo.com
        org 100h

        mov ax, 0013h                   ; mode 13h: 320x200, a byte a pixel at A000
        int 10h
        mov ax, 0A000h
        mov es, ax
        xor di, di
        xor dx, dx                      ; DL: the grid's row 0-15
.row:   mov bx, 12                      ; each row of swatches is 12 lines
.line:  mov al, dl
        shl al, 4                       ; colour = row * 16 + column
        mov cx, 16
.sw:    push cx
        mov cx, 20                      ; each swatch is 20 pixels wide
        rep stosb
        pop cx
        inc al
        loop .sw
        dec bx
        jnz .line
        inc dl
        cmp dl, 16
        jb .row
        mov dx, 1800h                   ; row 24: the prompt, in yellow
        mov bl, 0Eh
        call say
        xor ax, ax                      ; a key
        int 16h

        mov ax, 0012h                   ; mode 12h: 640x480, 16 colours in four planes
        int 10h
        mov dx, 3CEh
        mov ax, 0205h                   ; write mode 2: each byte written is a colour for 8 pixels
        out dx, ax
        xor di, di
        mov bx, 480
.bars:  xor al, al
        mov cx, 16
.bar:   push cx
        mov cx, 5                       ; 40 pixels a bar
        rep stosb
        pop cx
        inc al
        loop .bar
        dec bx
        jnz .bars
        mov ax, 0005h                   ; write mode 0 again, as the BIOS expects
        out dx, ax
        mov dx, 1D00h                   ; row 29
        mov bl, 0Fh
        call say
        xor ax, ax
        int 16h

        mov ax, 0003h
        int 10h
        mov dx, done
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h

; "Press a key" at DH:DL through the BIOS's teletype, in colour BL.
say:    mov ah, 02h
        push bx
        xor bh, bh
        int 10h
        pop bx
        mov si, prompt
.c:     lodsb
        or al, al
        jz .end
        mov ah, 0Eh
        int 10h
        jmp .c
.end:   ret

prompt: db 'Press a key', 0
done:   db 'VGA demo done.', 13, 10, '$'
