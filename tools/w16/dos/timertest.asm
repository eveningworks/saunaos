; timertest.com -- the PIT and the PIC for tools/hostchecks/dos16_hostcheck.py,
; as a game drives them: its own INT 8 handler (counting, then EOI itself --
; it does not chain), counter 0 reprogrammed to 1000 Hz, and HLT until 500
; interrupts have come. Counter 0 is then read through a latch twice, which
; must count down, and put back to 18.2 Hz with the old vector. It prints
; "TIMER OK" and ends with 0; the host check also asserts the run took about
; 500 emulated milliseconds, nearly all of them idle.
        bits 16
        org 0x100

        mov ax, 3508h
        int 21h
        mov [old8], bx
        mov [old8 + 2], es
        cli
        mov dx, int8
        mov ax, 2508h
        int 21h
        mov al, 36h                     ; counter 0, low then high byte, mode 3
        out 43h, al
        mov ax, 1193                    ; 1193182 / 1193: 1000 Hz
        out 40h, al
        mov al, ah
        out 40h, al
        sti
sleep:  hlt
        cmp word [count], 500
        jb sleep

        mov al, 00h                     ; latch counter 0, read it twice: a count, then a smaller one
        out 43h, al
        in al, 40h
        mov ah, al
        in al, 40h
        xchg al, ah
        mov bx, ax
        mov cx, 200
spin:   loop spin
        mov al, 00h
        out 43h, al
        in al, 40h
        mov ah, al
        in al, 40h
        xchg al, ah
        mov dx, s_count
        cmp ax, bx
        jae bad                         ; mode 3 counts down; 200 loops are far less than a period
        cmp bx, 1193
        ja bad

        cli
        mov al, 36h                     ; 18.2 Hz again, and the BIOS's handler
        out 43h, al
        xor al, al
        out 40h, al
        out 40h, al
        push ds
        lds dx, [old8]
        mov ax, 2508h
        int 21h
        pop ds
        sti
        mov dx, s_ok
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h
bad:    mov ah, 09h
        int 21h
        mov ax, 4C01h
        int 21h

int8:   inc word [cs:count]
        push ax
        mov al, 20h                     ; EOI: not chained, so the PIC is ours to answer
        out 20h, al
        pop ax
        iret

s_ok     db "TIMER OK", 13, 10, "$"
s_count  db "TIMER: counter 0 does not count down", 13, 10, "$"
old8     dd 0
count    dw 0
