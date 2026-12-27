; mousewin.com -- what the mouse driver tells Windows 3.x's enhanced mode (mouse16.c, "the virtual
; machines"), for tools/hostchecks/dos16_hostcheck.py: this program plays WIN386. INT 10h's calls no
; card has (F0h, EGA.SYS's; CCh, a card's own) leave every register alone, as MOUSE.COM needs to load.
; INT 2Fh 1605h must chain a startup structure whose instance data holds the driver's whole state: put
; back, the mouse is where it was then. 1607h for the mouse device names a callout, which gives a
; windowed box its mouse: position, buttons, and this program's own handler (0Ch) called with the
; events, a move with every one as MOUSE.COM 8.20 reports them. A press the window sends while IRQ 12
; waits is taken where the mouse was then, not where it has gone since (ARGS' timeline: a press at
; 600 ms, a move at 620). 1606h ends it -- and so does the end of a program that never says so, which the
; tail K is: this program runs itself with it first. Last, outside Windows, a mouse turned off through
; INT 15h C200h and on again through the 8042 calls the PS/2 BIOS's handler. Prints "MOUSEWIN OK" and
; ends with 0, or names the step that failed and ends with 1.
        bits 16
        cpu 386
        org 0x100

start:  cmp byte [82h], 'K'
        jne .first
        call windows
        mov ax, 4C00h
        int 21h
.first: mov sp, stack
        mov ah, 4Ah
        mov bx, (stack - start + 100h + 15) / 16
        int 21h
        mov [pblock + 4], cs
        mov [pblock + 8], cs
        mov [pblock + 12], cs
        mov ax, 4B00h
        mov dx, self
        mov bx, pblock
        int 21h
        mov dx, s_child
        jc fail
        push cs
        pop ds
        push cs
        pop es

        mov dx, s_int10
        mov ax, 0F012h
        call absent10
        mov ax, 0CC34h
        call absent10

        mov dx, s_reset
        xor ax, ax
        int 33h
        cmp ax, 0FFFFh
        jne fail

        mov dx, s_early                 ; no Windows yet: the device's call goes unanswered
        mov ax, 1607h
        mov bx, 000Ch
        xor cx, cx
        int 2Fh
        test cx, cx
        jnz fail

        mov dx, s_1605
        call windows
        test cx, cx
        jnz fail
        mov ax, es
        or ax, bx
        jz fail
        mov [sis], bx
        mov [sis + 2], es

        mov cx, 80                      ; the state at (80,40) kept, moved to (200,152), put back
        mov dx, 40
        call goto
        xor al, al
        call instances
        mov cx, 200
        mov dx, 152
        call goto
        mov dx, s_moved
        mov cx, 200
        mov bx, 152
        call at_
        mov al, 1
        call instances
        mov dx, s_inst
        mov cx, 80
        mov bx, 40
        call at_

        mov dx, s_1607
        mov ax, 1607h
        mov bx, 000Ch
        xor cx, cx
        int 2Fh
        cmp cx, 1
        jne fail
        push ds
        mov ax, 1607h
        mov bx, 000Ch
        mov cx, 1
        int 2Fh
        mov bp, ds
        pop ds
        test ax, ax
        jnz fail
        mov [callout], si
        mov [callout + 2], bp

        mov ax, 0Ch
        mov cx, 7Fh
        push cs
        pop es
        mov dx, heard
        int 33h
        mov dx, s_press                 ; pressed at (304,48): a move and the left button
        mov cx, 48
        mov bx, 304
        mov ax, 1
        call window
        cmp word [events], 1
        jne fail
        cmp word [cond], 3
        jne fail
        cmp word [buttons], 1
        jne fail
        mov cx, 304
        mov bx, 48
        call at_
        mov dx, s_release               ; released where it is: still with a move
        mov cx, 48
        mov bx, 304
        xor ax, ax
        call window
        cmp word [events], 2
        jne fail
        cmp word [cond], 5
        jne fail
        cmp word [buttons], 0
        jne fail

        mov dx, s_order                 ; IRQ 12 held back while the window sends a press, then a move
        mov cx, 80
        mov dx, 40
        call goto
        mov ax, 5
        xor bx, bx
        int 33h                         ; the presses so far taken
        in al, 0A1h
        or al, 10h
        out 0A1h, al
        mov cx, 19
        call ticks
        in al, 0A1h
        and al, 0EFh
        out 0A1h, al
        mov cx, 3
        call ticks
        mov ax, 5
        xor bx, bx
        int 33h
        mov si, dx
        mov dx, s_order
        cmp bx, 1
        jne fail
        cmp cx, 80
        jne fail
        cmp si, 40
        jne fail
        mov ax, 3
        int 33h
        mov dx, s_order
        cmp cx, 96
        jb fail

        mov dx, s_1606
        push dx
        push ds
        xor ax, ax
        mov ds, ax
        xor bx, bx
        xor cx, cx
        xor dx, dx
        mov ax, 1606h
        int 2Fh
        pop ds
        mov ax, 1607h
        mov bx, 000Ch
        xor cx, cx
        int 2Fh
        pop dx
        test cx, cx
        jnz fail

        push cs
        pop es
        mov bx, packet
        mov ax, 0C207h
        int 15h
        mov ax, 0C200h
        mov bh, 1
        int 15h
        mov ax, 0C200h
        mov bh, 0
        int 15h
        mov al, 0D4h
        out 64h, al
        mov al, 0F4h
        out 60h, al
        mov cx, 40                      ; ARGS moves the mouse at 2000 ms
.hear:  push cx
        mov cx, 1
        call ticks
        pop cx
        cmp word [packets], 0
        jne .heard
        loop .hear
        mov dx, s_deaf
        jmp fail
.heard: mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

fail:   mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; INT 10h with AX: every register as it was. DX the step's name.
absent10:
        mov bp, ax
        mov bx, 1234h
        mov cx, 5678h
        mov si, 9ABCh
        mov di, 0DEF0h
        int 10h
        cmp ax, bp
        jne fail
        cmp bx, 1234h
        jne fail
        cmp cx, 5678h
        jne fail
        cmp si, 9ABCh
        jne fail
        cmp di, 0DEF0h
        jne fail
        ret

; INT 2Fh 1605h as WIN386 says it: Windows 3.10 starts in enhanced mode. ES:BX the chain, CX not 0 a refusal.
windows:
        push dx
        push ds
        xor ax, ax
        mov es, ax
        mov ds, ax
        xor bx, bx
        xor cx, cx
        xor dx, dx
        xor si, si
        mov di, 030Ah
        mov ax, 1605h
        int 2Fh
        pop ds
        pop dx
        ret

goto:   mov ax, 4
        int 33h
        ret

; The position 03h gives must be (CX,BX). DX the step's name.
at_:    push dx
        push cx
        push bx
        mov ax, 3
        int 33h
        pop bx
        pop ax
        cmp dx, bx
        pop dx
        jne fail
        cmp cx, ax
        jne fail
        ret

; WIN386's callout: the pointer at (BX,CX) over the box, the buttons AX.
window: push dx
        mov dx, ax
        mov ax, 1
        xor si, si
        call far [callout]
        push cs
        pop ds
        pop dx
        ret

packet: inc word [cs:packets]
        retf

; CX timer ticks.
ticks:  push ax
        push es
        push word 40h
        pop es
.t:     mov ax, [es:6Ch]
.w:     hlt
        cmp ax, [es:6Ch]
        je .w
        loop .t
        pop es
        pop ax
        ret

heard:  inc word [cs:events]
        mov [cs:cond], ax
        mov [cs:buttons], bx
        retf

; Every startup structure's instance items: AL 0 copied out to `kept`, 1 put back.
instances:
        mov [way], al
        mov di, kept
        les bx, [sis]
.sis:   mov ax, es
        or ax, bx
        jz .done
        push es
        push bx
        les bx, [es:bx + 14]
        mov ax, es
        or ax, bx
        jz .next
.item:  mov ax, [es:bx]
        or ax, [es:bx + 2]
        jz .next
        mov cx, [es:bx + 4]
        push es
        push bx
        les bx, [es:bx]
.byte:  mov al, [es:bx]
        cmp byte [way], 0
        je .out
        mov al, [di]
        mov [es:bx], al
.out:   mov [di], al
        inc bx
        inc di
        loop .byte
        pop bx
        pop es
        add bx, 6
        jmp .item
.next:  pop bx
        pop es
        les bx, [es:bx + 2]
        jmp .sis
.done:  ret

sis     dw 0, 0
callout dw 0, 0
events  dw 0
cond    dw 0
buttons dw 0
packets dw 0
way     db 0
self    db "MOUSEWIN.COM", 0
tailk   db 2, " K", 13
pblock  dw 0, tailk, 0, 5Ch, 0, 6Ch, 0
s_ok      db "MOUSEWIN OK", 13, 10, "$"
s_int10   db "MOUSEWIN: INT 10h F0h or CCh changed a register", 13, 10, "$"
s_reset   db "MOUSEWIN: no driver", 13, 10, "$"
s_early   db "MOUSEWIN: 1607h answered before Windows", 13, 10, "$"
s_1605    db "MOUSEWIN: 1605h chained nothing", 13, 10, "$"
s_moved   db "MOUSEWIN: 04h did not move the mouse", 13, 10, "$"
s_inst    db "MOUSEWIN: the instance data is not the driver's state", 13, 10, "$"
s_1607    db "MOUSEWIN: 1607h gave no callout", 13, 10, "$"
s_press   db "MOUSEWIN: a press through the callout", 13, 10, "$"
s_release db "MOUSEWIN: a release through the callout", 13, 10, "$"
s_child   db "MOUSEWIN: could not run itself", 13, 10, "$"
s_order   db "MOUSEWIN: a press taken where the mouse went after it", 13, 10, "$"
s_deaf    db "MOUSEWIN: the 8042 turned the mouse on, its BIOS handler heard nothing", 13, 10, "$"
s_1606    db "MOUSEWIN: 1607h answered after 1606h", 13, 10, "$"
kept:   times 400h db 0
        align 16
stack:
