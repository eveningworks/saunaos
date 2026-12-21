; midframe.com -- a sprite erased and drawn again mid-frame, Dangerous Dave's way, for
; tools/hostchecks/dos16_hostcheck.py. Mode 13h; each of 180 frames: the frame's
; start waited for (the retrace's end), 200 scan lines into the picture, the
; white box at 140,80 (40x40) erased, 64 lines more, the box drawn again -- done
; long before the next retrace. A VGA never shows the box missing; a picture taken
; at an arbitrary instant does, one in every few (pc16.c's dos16_want_picture()).
; Lines are counted on port 3DAh's bit 0, which toggles each scan line's blanking.
; Ends with 0, still in mode 13h, the box drawn.
        bits 16
        org 0x100

        mov ax, 13h
        int 10h
        mov ax, 0A000h
        mov es, ax
        mov dx, 3DAh
        mov bp, 180
frame:  in al, dx                       ; out of any retrace
        test al, 8
        jnz frame
.into:  in al, dx                       ; into the next one
        test al, 8
        jz .into
.out:   in al, dx                       ; and out of it: the frame's first line
        test al, 8
        jnz .out
        mov cx, 200
        call lines
        xor al, al
        call box                        ; erased...
        mov cx, 64
        call lines
        mov al, 15
        call box                        ; ...and drawn again
        dec bp
        jnz frame
        mov ax, 4C00h
        int 21h

; CX scan lines: bit 0 of 3DAh changing CX times.
lines:  in al, dx
        and al, 1
        mov ah, al
.wait:  in al, dx
        and al, 1
        cmp al, ah
        je .wait
        mov ah, al
        dec cx
        jnz .wait
        ret

; The 40x40 box at 140,80 in colour AL.
box:    push dx
        mov di, 80 * 320 + 140
        mov dx, 40
.row:   mov cx, 40
        rep stosb
        add di, 320 - 40
        dec dx
        jnz .row
        pop dx
        ret
