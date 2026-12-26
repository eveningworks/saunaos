; autospd.com -- Auto's speed for a program of 386 code, for
; tools/hostchecks/dos16_hostcheck.py: 16-bit work counted for four BIOS ticks
; is the measure of the CPU's speed.
;   - fresh, and again after an "is this a 386?" test, asked 500 times (a
;     millisecond or two of 32-bit code): the same, within an eighth
;   - after a second of 32-bit code: at least 6 times as much (3000 to 26800
;     instructions a millisecond is 8.9)
;   - a child -- itself with the tail "c" -- of 16-bit code: the first speed again
; It prints "AUTO OK" and ends with 0; a step that fails names itself.
        bits 16
        org 0x100
        cpu 386

        mov sp, stack_top
        cmp byte [80h], 0
        jne child
        mov ah, 4Ah                     ; the rest of memory is the child's
        mov bx, 0x100
        int 21h

        call measure
        mov [slow], ax
        mov si, 500
.ask:   pushfd                          ; a program asking what it runs on
        pop eax
        mov ecx, eax
        xor eax, 1 << 18
        push eax
        popfd
        pushfd
        pop eax
        xor eax, ecx
        dec si
        jnz .ask
        call measure
        mov dx, s_detect
        mov bx, [slow]
        call near_bx
        jc bad

        mov cx, 18                      ; a second of 32-bit work
        call work32
        call measure
        mov dx, s_fast
        shr ax, 1
        jz bad
        xor dx, dx
        mov bx, 3
        div bx
        mov dx, s_fast
        cmp ax, [slow]
        jb bad

        mov ax, cs                      ; the child measures for itself: its errorlevel says
        mov [pb + 4], ax
        mov bx, pb
        mov dx, self
        mov ax, 4B00h
        int 21h
        mov dx, s_exec
        jc bad
        mov ah, 4Dh
        int 21h
        mov dx, s_child
        mov bx, [slow]
        mov cl, 5
        shr bx, cl
        xor ah, ah
        call near_bx
        jc bad
        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h
bad:    mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

child:  call measure                    ; the count's upper bits: a slow one fits in AL
        mov cl, 5
        shr ax, cl
        or ah, ah
        jz .fits
        mov al, 0FFh
.fits:  mov ah, 4Ch
        int 21h

; CF unless AX is within an eighth of BX, or one of it.
near_bx:
        sub ax, bx
        jns .pos
        neg ax
.pos:   mov cl, 3
        shr bx, cl
        inc bx
        cmp bx, ax
        ret

; AX: how many rounds of 16-bit work four whole BIOS ticks hold.
measure:
        push es
        mov ax, 40h
        mov es, ax
        mov bx, [es:6Ch]
.edge:  cmp bx, [es:6Ch]
        je .edge
        mov bx, [es:6Ch]
        add bx, 4
        xor ax, ax
.round: mov cx, 100
.spin:  loop .spin
        inc ax
        cmp bx, [es:6Ch]
        jne .round
        pop es
        ret

; 32-bit work for CX BIOS ticks.
work32: push es
        mov ax, 40h
        mov es, ax
        add cx, [es:6Ch]
.more:  add eax, 12345h
        rol eax, 3
        xor eax, 55AA55AAh
        cmp cx, [es:6Ch]
        jne .more
        pop es
        ret

s_detect db "a few 32-bit instructions changed the speed", 13, 10, "$"
s_fast  db "a second of 32-bit code is no faster", 13, 10, "$"
s_exec  db "cannot run itself again", 13, 10, "$"
s_child db "a 16-bit child does not start slow", 13, 10, "$"
s_ok    db "AUTO OK", 13, 10, "$"
self    db "AUTOSPD.COM", 0
tailc   db 1, "c", 13
        align 2
pb      dw 0, tailc, 0, 5Ch, 0, 6Ch, 0
slow    dw 0
        times 512 db 0
stack_top:
