; timertest.com -- the PIT and the PIC for tools/hostchecks/dos16_hostcheck.py,
; as a game drives them: its own INT 8 handler (counting, then EOI itself --
; it does not chain), counter 0 reprogrammed to 1000 Hz, and HLT until 500
; interrupts have come. Counter 0 is then read through a latch twice, which
; must count down, and put back to 18.2 Hz with the old vector. Then DOS's
; clock: 2Ch across 37 BIOS ticks (~2.03 s) must have moved by about 203
; hundredths -- emulated time, as CLOCK$ counts 40:6C -- and 2Dh's
; 12:34:56.78 must read back as it was set. It prints "TIMER OK" and ends
; with 0; the host check also asserts the run took about 2.5 emulated
; seconds, nearly all of them idle.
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

        call cs_now                     ; DOS's time across 37 ticks of the BIOS's
        mov si, ax
        push ds
        mov ax, 40h
        mov ds, ax
        mov bx, [6Ch]
ticks:  hlt
        mov ax, [6Ch]
        sub ax, bx
        cmp ax, 37
        jb ticks
        pop ds
        call cs_now
        sub ax, si
        jns .pos
        add ax, 6000                    ; a minute turned over
.pos:   mov dx, s_clock
        cmp ax, 190
        jb bad
        cmp ax, 215
        ja bad

        mov cx, 0C22h                   ; 2Dh: 12:34:56.78, then 2Ch reads it back
        mov dx, 384Eh
        mov ah, 2Dh
        int 21h
        mov dx, s_set
        test al, al
        jnz bad
        mov ah, 2Ch
        int 21h
        cmp cx, 0C22h
        jne bad_set
        cmp dh, 56
        jne bad_set
        cmp dl, 78
        jb bad_set
        cmp dl, 83                      ; a tick is ~5.5 hundredths
        ja bad_set
        mov cx, 0C22h                   ; DL 100: refused, AL FFh
        mov dx, 3864h
        mov ah, 2Dh
        int 21h
        mov dx, s_set
        cmp al, 0FFh
        jne bad
        mov dx, s_ok
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h
bad_set:
        mov dx, s_set
bad:    mov ah, 09h
        int 21h
        mov ax, 4C01h
        int 21h

; AX: the seconds and hundredths of DOS's time now, 0..5999
cs_now: mov ah, 2Ch
        int 21h
        mov al, dh
        mov ah, 0
        mov bl, 100
        mul bl
        mov dh, 0
        add ax, dx
        ret

int8:   inc word [cs:count]
        push ax
        mov al, 20h                     ; EOI: not chained, so the PIC is ours to answer
        out 20h, al
        pop ax
        iret

s_ok     db "TIMER OK", 13, 10, "$"
s_count  db "TIMER: counter 0 does not count down", 13, 10, "$"
s_clock  db "TIMER: 2Ch did not follow the BIOS's ticks", 13, 10, "$"
s_set    db "TIMER: 2Dh's time did not read back", 13, 10, "$"
old8     dd 0
count    dw 0
