; mousedemo.com -- the mouse in a DOS program: the driver's cursor shown, and
; the top row saying which cell the mouse is over, the buttons held and the
; left clicks counted (INT 33h 00h, 01h, 03h, 05h). `mousedemo p` drives the
; PS/2 mouse itself through the BIOS (INT 15h C2h), as Windows' MOUSE.DRV does,
; and the top row adds up the motion its packets carry. Esc ends it.
; tools/tests/gui/dos16_window_test.py reads its top row.
        bits 16
        org 0x100

        mov si, 81h                     ; the tail: P (or p) for the PS/2 BIOS
.tail:  lodsb
        cmp al, ' '
        je .tail
        or al, 20h
        cmp al, 'p'
        je ps2

        xor ax, ax                      ; reset: is there a driver?
        int 33h
        cmp ax, 0FFFFh
        je have
        mov dx, s_none
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

have:   mov ah, 1                       ; the text cursor off: the mouse's is the one to see
        mov cx, 2000h
        int 10h
        mov dx, 0100h
        call goto
        mov dx, s_help
        mov ah, 9
        int 21h
        mov ax, 1                       ; the mouse's cursor on
        int 33h

again:  mov ax, 3
        int 33h
        mov [btn], bx
        shr cx, 3                       ; 8 positions a column, 8 a row
        mov [col], cx
        shr dx, 3
        mov [row], dx
        mov ax, 5                       ; left presses since the last look
        xor bx, bx
        int 33h
        add [clicks], bx
        call show
        mov ah, 1                       ; a key? Esc ends
        int 16h
        jz idle
        xor ah, ah
        int 16h
        cmp al, 27
        je done
idle:   hlt
        jmp again

done:   mov ax, 2
        int 33h
        mov ah, 1
        mov cx, 0D0Eh
        int 10h
        mov dx, 0300h
        call goto
        mov dx, s_bye
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

; --- the PS/2 BIOS -----------------------------------------------------------------

ps2:    mov ah, 1                       ; the text cursor off
        mov cx, 2000h
        int 10h
        mov dx, 0100h
        call goto
        mov dx, s_phelp
        mov ah, 9
        int 21h
        mov ax, 0C205h                  ; three-byte packets, then the handler, then on
        mov bh, 3
        int 15h
        jc .none
        mov ax, 0C207h
        push cs
        pop es
        mov bx, packet
        int 15h
        jc .none
        mov ax, 0C200h
        mov bh, 1
        int 15h
        jnc .loop
.none:  mov dx, s_noaux
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h
.loop:  call pshow
        mov ah, 1
        int 16h
        jz .idle
        xor ah, ah
        int 16h
        cmp al, 27
        je .done
.idle:  hlt
        jmp .loop
.done:  mov ax, 0C200h                  ; off, and no handler: it is about to be freed
        mov bh, 0
        int 15h
        mov ax, 0C207h
        xor bx, bx
        mov es, bx
        int 15h
        mov ah, 1
        mov cx, 0D0Eh
        int 10h
        mov dx, 0300h
        call goto
        mov dx, s_bye
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

; The BIOS's far call with a packet: status, x, y and 0 pushed in that order (the status's bits 4 and 5
; the signs).
packet: push bp
        mov bp, sp
        push ax
        push ds
        push cs
        pop ds
        mov ax, [bp+12]                 ; the status
        and ax, 7
        mov [btn], ax
        mov al, [bp+10]                 ; x, its sign in bit 4
        xor ah, ah
        test byte [bp+12], 10h
        jz .x
        mov ah, 0FFh
.x:     add [px], ax
        mov al, [bp+8]                  ; y, counting up, its sign in bit 5
        xor ah, ah
        test byte [bp+12], 20h
        jz .y
        mov ah, 0FFh
.y:     sub [py], ax
        pop ds
        pop ax
        pop bp
        retf

; The top row: "PS/2 motion X across, Y down. Buttons B." and blanks after it.
pshow:  mov di, line
        mov si, s_ps2
        call copy
        mov ax, [px]
        call snum
        mov si, s_across
        call copy
        mov ax, [py]
        call snum
        mov si, s_down
        call copy
        mov ax, [btn]
        call num
        jmp tail_out

snum:   test ax, ax                     ; AX signed, at DI
        jns num
        mov byte [di], '-'
        inc di
        neg ax
        jmp num

; The top row: "Mouse at column C, row R. Buttons B, clicks N." and blanks after it.
show:   mov di, line
        mov si, s_at
        call copy
        mov ax, [col]
        call num
        mov si, s_row
        call copy
        mov ax, [row]
        call num
        mov si, s_btn
        call copy
        mov ax, [btn]
        call num
        mov si, s_clicks
        call copy
        mov ax, [clicks]
        call num
tail_out:
        mov byte [di], '.'
        inc di
        mov cx, line + 79
        sub cx, di
        mov al, ' '
        rep stosb
        mov byte [di], '$'
        xor dx, dx
        call goto
        mov dx, line
        mov ah, 9
        int 21h
        ret

copy:   lodsb                           ; SI's string to DI, up to its 0
        test al, al
        jz .end
        stosb
        jmp copy
.end:   ret

num:    mov bx, 10                      ; AX in decimal at DI
        xor cx, cx
.div:   xor dx, dx
        div bx
        push dx
        inc cx
        test ax, ax
        jnz .div
.put:   pop ax
        add al, '0'
        stosb
        loop .put
        ret

goto:   mov ah, 2                       ; the BIOS's cursor to row DH, column DL
        xor bh, bh
        int 10h
        ret

col     dw 0
row     dw 0
btn     dw 0
clicks  dw 0
px      dw 0
py      dw 0
s_at     db "Mouse at column ", 0
s_row    db ", row ", 0
s_btn    db ". Buttons ", 0
s_clicks db ", clicks ", 0
s_help   db "Move the mouse and click. Esc ends.$"
s_bye    db "Bye.$"
s_none   db "No mouse driver.$"
s_ps2    db "PS/2 motion ", 0
s_across db " across, ", 0
s_down   db " down. Buttons ", 0
s_phelp  db "PS/2 mouse through the BIOS: move it and click. Esc ends.$"
s_noaux  db "No PS/2 mouse.$"
line     times 81 db 0
