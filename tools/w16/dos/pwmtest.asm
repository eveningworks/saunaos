; pwmtest.com -- the PC speaker as RealSound played samples, for tools/hostchecks/dos16_hostcheck.py:
; counter 0 interrupts at about 16 kHz, and each interrupt starts counter 2 afresh in mode 0 with a
; pulse width -- OUT low for that many clocks, then high -- so the speaker's level over the period is
; the sample. 16 periods at a narrow pulse, then 16 at a wide one: a square wave of 16124 / 32 Hz,
; about 504 Hz, for half a second. The host check measures it from `run --wav`. Ends with 0.
        bits 16
        org 0x100

PERIOD  equ 74                          ; counter 0's count: 1193182 / 74, about 16124 Hz

        mov ax, 3508h
        int 21h
        mov [old8], bx
        mov [old8 + 2], es
        cli
        mov dx, int8
        mov ax, 2508h
        int 21h
        mov al, 34h                     ; counter 0, both bytes, mode 2
        out 43h, al
        mov al, PERIOD
        out 40h, al
        xor al, al
        out 40h, al
        in al, 61h                      ; counter 2's gate and the speaker's data bit on
        or al, 3
        out 61h, al
        sti
sleep:  hlt
        cmp word [count], 8062          ; half a second
        jb sleep

        cli
        in al, 61h
        and al, 0FCh
        out 61h, al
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
        mov ax, 4C00h
        int 21h

int8:   push ax
        inc word [cs:count]
        mov al, 0B0h                    ; counter 2, both bytes, mode 0: OUT low until the count ends
        out 43h, al
        mov al, 14                      ; a narrow pulse: high for most of the period
        test word [cs:count], 16
        jz .narrow
        mov al, 60                      ; a wide one: low for most of it
.narrow:
        out 42h, al
        xor al, al
        out 42h, al
        mov al, 20h
        out 20h, al
        pop ax
        iret

old8    dd 0
count   dw 0
