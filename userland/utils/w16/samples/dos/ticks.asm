; ticks.asm -- the BIOS clock in w16's DOS window: the tick count at 0040:006C (18.2 a second), its low
; word printed in decimal on the middle row each time it changes, halting between ticks, until a key.
; It moves with no key pressed, so tools/tests/gui/dos16_window_test.py restores a snapshot of it and
; reads the count going on by itself. Run: w16 /usr/share/w16/dos/ticks.com
        org 100h

        mov ah, 01h                     ; the cursor off: only the digits change
        mov cx, 2000h
        int 10h
        mov ax, 40h
        mov es, ax
.wait:  mov ah, 01h                     ; a key ends it
        int 16h
        jnz .end
        mov ax, [es:6Ch]
        cmp ax, [last]
        je .idle
        mov [last], ax
        mov di, buf + 4                 ; five digits, right to left
        mov bx, 10
        mov cx, 5
.dig:   xor dx, dx
        div bx
        add dl, '0'
        mov [di], dl
        dec di
        loop .dig
        mov ah, 02h                     ; row 12, column 0
        xor bh, bh
        mov dx, 0C00h
        int 10h
        mov dx, buf
        mov ah, 09h
        int 21h
.idle:  sti
        hlt                             ; until the next interrupt: the timer's tick, or a key
        jmp .wait

.end:   xor ax, ax                      ; the key taken, so it does not reach the prompt
        int 16h
        mov ax, 4C00h
        int 21h

buf:    db '00000$'
last:   dw 0FFFFh
