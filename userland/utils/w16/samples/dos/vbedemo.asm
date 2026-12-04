; vbedemo.asm -- VESA's SVGA modes in w16's DOS window (docs/design/dos-design.md, "VESA as built"):
; 800x600 in 256 colours (103h), the VGA's default palette as a 16x16 grid drawn through the 64 KiB
; bank at A000, a key, then 1024x768 in 65,536 colours (117h) as red, green and blue ramps, a key,
; then back to text. Run: w16 /usr/share/w16/dos/vbedemo.com
        org 100h
        cpu 386

        mov ax, 4F02h                   ; 103h: 800x600, a byte a pixel
        mov bx, 0103h
        int 10h
        cmp ax, 004Fh
        jne novesa
        mov word [pitch], 800
        xor bp, bp                      ; BP: the grid's line, 0-575
.line:  mov ax, bp
        xor dx, dx
        mov cx, 35                      ; 35 lines a swatch row
        div cx
        shl al, 4
        mov [colour], al                ; this row's first colour
        movzx eax, bp
        add eax, 12                     ; the grid starts at (16,12)
        movzx ecx, word [pitch]
        mul ecx
        add eax, 16
        mov edi, eax
        mov cx, 16
.sw:    push cx
        mov al, [colour]
        mov cx, 44                      ; 48 pixels a swatch, the last 4 of them black
        call span
        add edi, 44
        xor al, al
        mov cx, 4
        call span
        add edi, 4
        inc byte [colour]
        pop cx
        loop .sw
        inc bp
        cmp bp, 560
        jb .line
        mov dx, 2402h                   ; row 36, column 2
        mov bl, 0Eh
        mov si, say256
        call say
        xor ax, ax
        int 16h

        mov ax, 4F02h                   ; 117h: 1024x768, 5:6:5 in a word a pixel
        mov bx, 0117h
        int 10h
        cmp ax, 004Fh
        jne novesa
        mov word [pitch], 2048
        mov word [bank], 0FFFFh         ; the mode set put bank 0 back
        xor bp, bp
.hline: mov ax, bp                      ; three bands of 256 lines: red, green, blue
        xor dx, dx
        mov cx, 256
        div cx
        mov [band], al
        movzx eax, bp
        movzx ecx, word [pitch]
        mul ecx
        mov edi, eax
        xor bx, bx                      ; BX: the step, 0-31, 32 pixels each
.step:  mov ax, bx
        cmp byte [band], 1
        je .green
        ja .blue
        shl ax, 11
        jmp .put
.green: shl ax, 6                       ; green has 6 bits: twice the step
.blue:  nop
.put:   mov cx, 32
        call span16
        add edi, 64
        inc bx
        cmp bx, 32
        jb .step
        inc bp
        cmp bp, 768
        jb .hline
        xor ax, ax
        int 16h

        mov ax, 0003h
        int 10h
        mov dx, done
        jmp out

novesa: mov ax, 0003h
        int 10h
        mov dx, none
out:    mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h

; CX pixels of colour AL from video memory's byte EDI on (EDI kept), through the bank its bytes are in.
span:   push edi
        push cx
.more:  call window                     ; DI is EDI's low word: the byte's offset in its bank
        mov [es:di], al
        inc edi
        loop .more
        pop cx
        pop edi
        ret

; CX pixels of colour AX, two bytes each, from byte EDI on (EDI kept). One bank for the run: a
; 64-byte step on 2048-byte lines never crosses a 64 KiB boundary.
span16: push edi
        call window
        rep stosw
        pop edi
        ret

; ES:DI the byte at video memory's EDI: A000, with the bank switched to EDI's 64 KiB when it is not there yet.
window: push ax
        push bx
        push dx
        mov edx, edi
        shr edx, 16
        cmp dx, [bank]
        je .same
        mov [bank], dx
        xor bx, bx
        mov ax, 4F05h
        int 10h
.same:  mov ax, 0A000h
        mov es, ax
        pop dx
        pop bx
        pop ax
        ret

; The $-less string at SI at DH:DL through the BIOS's teletype, in colour BL.
say:    mov ah, 02h
        push bx
        xor bh, bh
        int 10h
        pop bx
.c:     lodsb
        or al, al
        jz .end
        mov ah, 0Eh
        int 10h
        jmp .c
.end:   ret

pitch   dw 0
bank    dw 0FFFFh
colour  db 0
band    db 0
say256  db "VESA 800x600, 256 colours: the VGA's palette. Press a key", 0
done    db "VESA demo done.", 13, 10, "$"
none    db "No VESA BIOS here.", 13, 10, "$"
