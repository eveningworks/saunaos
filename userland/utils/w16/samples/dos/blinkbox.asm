; blinkbox.com [s|b|f] -- a box that is really gone when a monitor would show it, Sopwith's way
; (everything erased, then everything drawn), for the Reduce flicker checks (dos16.c's
; dos16_steady(); tools/hostchecks/dos16_hostcheck.py, tools/tests/gui/dos16_window_test.py).
; Mode 13h; the 40x40 white box at 140,80 is gone for 2 retraces of every 6 -- with the tail "s"
; for 5 of every 10, a blink a person is meant to see. Under it a 40x2 line changes colour at
; every retrace: a picture that never holds still. With the tail "b" the line is 40 high, so most
; of what vanishes is gone for good, as in a scrolling game. 400 retraces, or for ever with the
; tail "f". Ends with 0, still in mode 13h, the box drawn.
        bits 16
        org 0x100

        mov ax, 13h
        int 10h
        mov ax, 0A000h
        mov es, ax
        mov dx, 3DAh
        mov bl, [82h]                   ; the tail's letter
        mov cx, 0204h                   ; CH retraces gone, CL drawn
        cmp bl, 'b'
        jne .slow
        mov byte [lines], 40
.slow:  cmp bl, 's'
        jne .go
        mov cx, 0505h
.go:    mov [gone], cx
        mov bp, 400
.loop:  mov al, 15
        call box
        mov cl, [gone]
        call frames
        xor al, al
        call box
        mov cl, [gone + 1]
        call frames
        cmp bl, 'f'
        je .loop
        test bp, bp
        jns .loop
        mov al, 15
        call box
        mov ax, 4C00h
        int 21h

; CL retraces, the line in its next colour at each one's end; BP counts them down.
frames: in al, dx
        test al, 8
        jz frames
.out:   in al, dx
        test al, 8
        jnz .out
        dec bp
        inc byte [colour]
        and byte [colour], 7
        mov al, [colour]
        add al, 32
        mov di, 130 * 320 + 140
        movzx si, byte [lines]
.line:  call row
        dec si
        jnz .line
        dec cl
        jnz frames
        ret

; The 40x40 box at 140,80 in colour AL.
box:    mov di, 80 * 320 + 140
        mov si, 40
.row:   call row
        dec si
        jnz .row
        ret
row:    push cx                         ; 40 pixels of AL at DI, which moves a line down
        mov cx, 40
        rep stosb
        add di, 320 - 40
        pop cx
        ret

gone    dw 0
colour  db 0
lines   db 2
