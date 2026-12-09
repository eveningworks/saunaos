; latchtest.com -- the VGA takes the display start and the panning once a frame
; (userland/utils/w16/vgacard16.c's latched()), for tools/hostchecks/dos16_hostcheck.py: the start as
; the vertical retrace begins, the panning as it ends. Mode X with two pictures: at offset 0 each plane
; filled with its own colour (plane p is colour 1 + p, so pixel x shows colour 1 + ((x + panning) & 3)),
; at 4000h every plane colour 5. The tail picks a case, and the program ends at once, the picture as
; the CRTC has it then (`run --probe`):
;   (none)  the start set to 4000h just after a retrace ends, a few lines waited: still the first picture
;   R       ...and inside the next retrace, where no new frame has been shown yet: still the first
;   W       ...and that retrace over: the second picture
;   P       the panning set to 2 inside a retrace: still 0
;   PW      ...and that retrace's end passed: 2
        bits 16
        org 0x100

start:
        mov ax, 0013h
        int 10h
        mov dx, 3C4h
        mov ax, 0604h                   ; chain 4 off: mode X
        out dx, ax
        mov dx, 3D4h
        mov ax, 0014h                   ; underline location: byte addressing
        out dx, ax
        mov ax, 0E317h                  ; mode control: byte mode
        out dx, ax

        push 0A000h
        pop es
        mov bl, 1                       ; plane p (map mask 1 << p) holds colour 1 + p at 0-3FFFh
        mov ah, 1
.plane: mov dx, 3C4h
        mov al, 02h
        out dx, ax
        xor di, di
        mov al, bl
        mov cx, 4000h
        rep stosb
        inc bl
        shl ah, 1
        cmp ah, 10h
        jb .plane
        mov dx, 3C4h
        mov ax, 0F02h                   ; all four: colour 5 at 4000h-7FFFh
        out dx, ax
        mov di, 4000h
        mov al, 5
        mov cx, 4000h
        rep stosb

        mov si, 81h                     ; the tail's first letter
.skip:  lodsb
        cmp al, ' '
        je .skip
        cmp al, 'P'
        je pan

        call retrace_end                ; the start, written in the picture
        mov dx, 3D4h
        mov ax, 400Ch
        out dx, ax
        mov ax, 000Dh
        out dx, ax
        call lines
        cmp byte [si - 1], 'W'          ; W and R alone: the letter just read
        je .w
        cmp byte [si - 1], 'R'
        jne done
        call retrace_start              ; R: inside the retrace, where a monitor still shows the last frame
        jmp done
.w:     call retrace_start              ; W: the retrace over, the new frame shown
        call retrace_end
        jmp done

pan:    call retrace_start              ; the panning, written in the retrace
        mov dx, 3DAh
        in al, dx                       ; the attribute controller's flip-flop to its index
        mov dx, 3C0h
        mov al, 33h                     ; 13h, the screen kept on
        out dx, al
        mov al, 2
        out dx, al
        cmp byte [si], 'W'
        jne done
        call retrace_end
        call lines
done:   mov ax, 4C00h
        int 21h

retrace_start:                          ; until port 3DAh's bit 3 rises
        mov dx, 3DAh
.out:   in al, dx
        test al, 8
        jnz .out
.in:    in al, dx
        test al, 8
        jz .in
        ret

retrace_end:                            ; until it falls
        mov dx, 3DAh
.in:    in al, dx
        test al, 8
        jz .in
.out:   in al, dx
        test al, 8
        jnz .out
        ret

lines:                                  ; 64 of the picture's lines (bit 0 a line's blanking), about 2 ms
        mov dx, 3DAh
        mov cx, 64
.l:     in al, dx
        test al, 1
        jz .l
.h:     in al, dx
        test al, 1
        jnz .h
        loop .l
        ret
