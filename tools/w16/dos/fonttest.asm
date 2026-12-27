; fonttest.com -- text mode's fonts in the VGA's plane 2 (userland/utils/w16/vgacard16.c, bios16.c's
; INT 10h 11h), for tools/hostchecks/dos16_hostcheck.py. Mode 3, then 1112h: the ROM's 8x8 font and
; 80x50 cells. On the last row: 'A' (07h), 80h loaded by 1100h (8 lines, every other one lit), and
; 81h written into plane 2 straight through the sequencer and graphics controller, as Impulse
; Tracker loads its characters (each line 0Fh: the right four dots). The tail picks a case, and the
; program ends at once, the picture as the card has it then (`run --probe`):
;   (none)  as above, 9-dot cells: 81h's ninth dot blank
;   8       the sequencer's clocking mode set to 8-dot cells: 81h's ninth dot repeats its eighth
;   M       1103h: map A (attribute bit 3) is map 1, where 1100h put a solid 'A'; the row's 'A' at 07h
;           stays the ROM's, one more 'A' at 0Fh is solid
;   G       plane 2 opened at A000 with the graphics bit set too (06h = 05h) and closed again, nothing
;           written, as WIN386's display device saves the font: the picture is the first case's
        bits 16
        org 0x100

start:
        mov ax, 0003h
        int 10h
        mov ax, 1112h                   ; the ROM's 8x8 font into map 0, 80x50
        xor bl, bl
        int 10h

        mov ax, 1100h                   ; 80h: 8 lines, every other one lit
        mov bx, 0800h
        mov cx, 1
        mov dx, 80h
        push cs
        pop es
        mov bp, stripes
        int 10h

        call plane2                     ; 81h straight into plane 2
        push 0A000h
        pop es
        mov di, 81h * 32
        mov cx, 8
        mov al, 0Fh
        rep stosb
        call text_again

        cmp byte [80h], 2
        jb .draw
        cmp byte [82h], '8'
        jne .maps
        mov dx, 3C4h                    ; clocking mode: 8-dot cells
        mov al, 1
        out dx, al
        inc dx
        in al, dx
        or al, 1
        out dx, al
        jmp .draw
.maps:  cmp byte [82h], 'G'
        jne .map
        mov dx, 3C4h
        mov ax, 0402h
        out dx, ax
        mov ax, 0604h
        out dx, ax
        mov dx, 3CEh
        mov ax, 0204h
        out dx, ax
        mov ax, 0005h
        out dx, ax
        mov ax, 0506h
        out dx, ax
        call text_again
        jmp .draw
.map:   cmp byte [82h], 'M'
        jne .draw
        mov ax, 1100h                   ; a solid 'A' into map 1
        mov bx, 0801h
        mov cx, 1
        mov dx, 'A'
        push cs
        pop es
        mov bp, solid
        int 10h
        mov ax, 1103h                   ; map A = 1, map B = 0
        mov bl, 04h
        int 10h

.draw:  push 0B800h
        pop es
        mov di, 49 * 160
        mov ax, 0741h                   ; 'A'
        stosw
        mov ax, 0780h
        stosw
        mov ax, 0781h
        stosw
        mov ax, 0F41h                   ; 'A' with attribute bit 3
        stosw
        mov ax, 4C00h
        int 21h

; Plane 2 at A000, as a font loader reaches it: map mask 4, sequential, odd/even off, A000 mapped.
plane2: mov dx, 3C4h
        mov ax, 0402h
        out dx, ax
        mov ax, 0704h
        out dx, ax
        mov dx, 3CEh
        mov ax, 0204h
        out dx, ax
        mov ax, 0005h
        out dx, ax
        mov ax, 0406h
        out dx, ax
        ret

; ...and back to text mode's planes 0 and 1, odd/even, B800.
text_again:
        mov dx, 3C4h
        mov ax, 0302h
        out dx, ax
        mov ax, 0304h
        out dx, ax
        mov dx, 3CEh
        mov ax, 0004h
        out dx, ax
        mov ax, 1005h
        out dx, ax
        mov ax, 0E06h
        out dx, ax
        ret

stripes db 0FFh, 0, 0FFh, 0, 0FFh, 0, 0FFh, 0
solid   db 0FFh, 0FFh, 0FFh, 0FFh, 0FFh, 0FFh, 0FFh, 0FFh
