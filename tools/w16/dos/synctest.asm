; synctest.com -- IRQ 0 synced to the vertical retrace, Tyrian 2000's way, for
; tools/hostchecks/dos16_hostcheck.py. Each frame: IRQ 0 masked, a wait for the
; next retrace to start, counter 0 reloaded in mode 3 with 4300h -- a little
; LONGER than a 70 Hz frame, so the count never runs out -- and IRQ 0 unmasked
; for a few instructions only. On the 8254 the control word sets OUT high, and
; OUT was low (the period's second half): that edge is the frame's one IRQ 0,
; taken at the unmask. 20 frames must give about 20 interrupts; it prints
; "SYNC OK" and ends with 0, or "SYNC: ..." and 1.
        bits 16
        org 0x100

        mov ax, 3508h
        int 21h
        mov [old8], bx
        mov [old8 + 2], es
        mov dx, int8
        mov ax, 2508h
        int 21h
        mov word [count], 0

        mov cx, 20
frame:  in al, 21h                      ; IRQ 0 masked while the frame is waited for
        or al, 1
        out 21h, al
        mov dx, 3DAh
out_vr: in al, dx                       ; out of any retrace
        test al, 8
        jnz out_vr
to_vr:  in al, dx                       ; to the next one's start
        test al, 8
        jz to_vr
        mov al, 36h                     ; counter 0, low then high byte, mode 3
        out 43h, al
        mov ax, 4300h                   ; 17152 clocks: 14.37 ms, a frame is 14.29
        out 40h, al
        mov al, ah
        out 40h, al
        in al, 21h                      ; unmasked: the control word's IRQ 0 comes now
        and al, 0FEh
        out 21h, al
        loop frame

        in al, 21h                      ; the count is the frames' interrupts alone
        or al, 1
        out 21h, al
        mov bx, [count]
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
        in al, 21h
        and al, 0FEh
        out 21h, al
        mov dx, s_few
        cmp bx, 19                      ; the first frame's may come or not: OUT's phase at the start
        jb bad
        mov dx, s_many
        cmp bx, 21
        ja bad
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

s_ok     db "SYNC OK", 13, 10, "$"
s_few    db "SYNC: fewer IRQ 0s than frames", 13, 10, "$"
s_many   db "SYNC: more IRQ 0s than frames", 13, 10, "$"
old8     dd 0
count    dw 0
