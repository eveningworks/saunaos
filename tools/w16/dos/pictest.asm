; pictest.com -- the screens a game goes through, for the picture Retro Launcher keeps of it
; (userland/utils/w16/pic16.c), in tools/hostchecks/dos16_hostcheck.py. The tail picks a case:
;   T   a bright text banner; mode 13h: black, a small logo on black, a grey console, THE TITLE (bright
;       squares, the first yellow), all standing still; squares of colours 1-6 moving every tick; a
;       "Quit?" on black. The title is the one to keep
;   M   the same with no title: a moving picture, not the banner, the console or the "Quit?"
;   X   text alone: a screen full of yellow, then two seconds of nothing. The full one
        bits 16
        org 0x100

start:
        mov al, [82h]
        mov [which], al
        mov ax, 0003h
        int 10h
        mov ax, 2EDBh                   ; full blocks, yellow on green
        call text
        cmp byte [which], 'X'
        jne .game
        mov bx, 60
        call wait_bx
        mov ax, 0720h
        call text
        mov bx, 30
        call wait_bx
        jmp done

.game:  mov bx, 40
        call wait_bx
        mov ax, 0013h
        int 10h
        mov bx, 50                      ; black
        call wait_bx
        mov al, 15                      ; a logo: 60 x 20 white
        mov dx, 60
        mov cx, 20
        call box
        mov bx, 70
        call wait_bx
        mov al, 24                      ; a console: a grey 200 x 150, no colour at all
        mov dx, 200
        mov cx, 150
        call box
        mov bx, 70
        call wait_bx
        cmp byte [which], 'M'
        je .moving
        mov byte [first], 9             ; the title: colours 9-14
        mov byte [phase], 5             ; the first square 14, yellow
        call squares
        mov bx, 80
        call wait_bx
.moving:
        mov byte [first], 1
        mov word [left], 150
.step:  inc byte [phase]
        call squares
        mov bx, 1
        call wait_bx
        dec word [left]
        jnz .step
        mov ax, 0013h
        int 10h
        mov al, 4                       ; "Quit?"
        mov dx, 40
        mov cx, 8
        call box
        mov bx, 40
        call wait_bx
done:   mov ax, 0003h
        int 10h
        mov ax, 4C00h
        int 21h

; The text screen filled with the cell AX.
text:   push word 0B800h
        pop es
        xor di, di
        mov cx, 2000
        rep stosw
        ret

; DX x CX pixels of colour AL near the middle of the screen.
box:    push word 0A000h
        pop es
        mov di, 320 * 20 + 40
.row:   push cx
        push di
        mov cx, dx
        rep stosb
        pop di
        add di, 320
        pop cx
        loop .row
        ret

; The screen in 32 x 25 squares: colour [first] + (column + row + [phase]) mod 6.
squares:
        push word 0A000h
        pop es
        xor di, di
        xor dx, dx                      ; the line
.line:  xor si, si                      ; the column
.sq:    mov ax, dx
        mov bl, 25
        div bl
        xor ah, ah
        add ax, si
        add al, [phase]
        mov bl, 6
        div bl
        mov al, ah
        add al, [first]
        mov cx, 32
        rep stosb
        inc si
        cmp si, 10
        jb .sq
        inc dx
        cmp dx, 200
        jb .line
        ret

; BX timer ticks, 55 ms each.
wait_bx:
        push word 40h
        pop fs
.next:  mov ax, [fs:6Ch]
.same:  hlt
        cmp ax, [fs:6Ch]
        je .same
        dec bx
        jnz .next
        ret

which:  db 0
first:  db 0
phase:  db 0
left:   dw 0
