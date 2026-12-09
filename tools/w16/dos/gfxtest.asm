; gfxtest.asm -- DOS stage 2's graphics, one mode a run (dos16_hostcheck.py's "gfx" cases).
; The tail's first letter picks the mode: 1 (13h), 2 (12h planar), X (mode X), 4 (CGA mode 4),
; T (40-column text). Each run checks the card's data paths itself -- the latches, the write
; and read modes, the map mask, the DAC (in 13h by string I/O too), the BIOS's pixels -- and ends with the number of the
; first check that failed (0: all passed), leaving its picture for the host check's probes.
        org 100h

start:  mov si, 81h
.skip:  lodsb
        cmp al, ' '
        je .skip
        cmp al, '1'
        je m13
        cmp al, '2'
        je m12
        cmp al, 'X'
        je mx
        cmp al, 'x'
        je mx
        cmp al, '4'
        je m4
        jmp mt

fail:   mov ah, 4Ch                     ; AL: the failed check's number
        int 21h
done:   mov ax, 4C00h
        int 21h

; --- mode 13h: chained, plain memory -----------------------------------------------------------
m13:    mov ax, 0013h
        int 10h
        mov ax, 0A000h
        mov es, ax
        mov byte [es:0], 4              ; (0,0) red
        mov byte [es:320*10+10], 200    ; (10,10) DAC 200, set below through the ports
        mov dx, 3C8h
        mov al, 200
        out dx, al
        inc dx
        mov al, 63
        out dx, al
        mov al, 32
        out dx, al
        mov al, 0
        out dx, al
        mov ax, 0C09h                   ; the BIOS's pixel: (5,0) colour 9
        xor bx, bx
        mov cx, 5
        xor dx, dx
        int 10h
        mov al, 1
        cmp byte [es:5], 9
        jne fail
        mov ah, 0Dh                     ; ...and read back (10,10)
        mov cx, 10
        mov dx, 10
        int 10h
        cmp al, 200
        mov al, 2
        jne fail
        mov ax, 1015h                   ; DAC 200 as the ports set it
        mov bx, 200
        int 10h
        mov al, 3
        cmp dh, 63
        jne fail
        cmp cx, 2000h
        jne fail
        mov ah, 0Fh
        int 10h
        cmp al, 13h
        mov al, 4
        jne fail
        mov ax, 0C9Fh                   ; colour 9Fh at (6,0): all 8 bits a colour, no XOR in 256-colour modes
        xor bx, bx
        mov cx, 6
        xor dx, dx
        int 10h
        mov al, 5
        cmp byte [es:6], 9Fh
        jne fail
        mov dx, 3C8h                    ; DAC 201 by REP OUTSB, read back by REP INSB (a palette load's
        mov al, 201                     ; string I/O: Wolfenstein 3-D's)
        out dx, al
        inc dx
        mov si, rgb
        mov cx, 3
        cld
        rep outsb
        mov al, 6
        cmp si, rgb + 3
        jne fail
        mov dx, 3C7h
        mov al, 201
        out dx, al
        mov dx, 3C9h
        push es
        push ds
        pop es
        mov di, rgbin
        mov cx, 3
        rep insb
        pop es
        mov al, 7
        cmp di, rgbin + 3
        jne fail
        mov si, rgb
        mov di, rgbin
        mov cx, 3
        push es
        push ds
        pop es
        repe cmpsb
        pop es
        jne fail
        mov ah, 02h                     ; 'A' in yellow at row 2, column 0: the 8x8 font
        xor bx, bx
        mov dx, 0200h
        int 10h
        mov ax, 0E41h
        mov bx, 000Eh
        int 10h
        jmp done

; --- mode 12h: planar, through the latches ---------------------------------------------------
gc:     mov dx, 3CEh                    ; GC register AL := AH
        out dx, ax
        ret
seq:    mov dx, 3C4h
        out dx, ax
        ret

m12:    mov ax, 0012h
        int 10h
        mov ax, 0A000h
        mov es, ax
        mov ax, 0205h                   ; write mode 2: the byte a colour, under the bit mask
        call gc
        mov ax, 8008h
        call gc
        mov al, [es:0]
        mov byte [es:0], 5              ; (0,0) colour 5
        mov ax, 0005h
        call gc
        mov ax, 0FF08h
        call gc
        mov ax, 0D00h                   ; the BIOS reads the planes
        xor bx, bx
        xor cx, cx
        xor dx, dx
        int 10h
        cmp al, 5
        mov al, 11
        jne fail
        mov ax, 0D00h
        mov cx, 1
        xor dx, dx
        int 10h
        cmp al, 0
        mov al, 12
        jne fail
        mov ax, 0805h                   ; read mode 1: which of byte 0's pixels are colour 5
        call gc
        mov ax, 0502h
        call gc
        mov ax, 0F07h
        call gc
        mov al, [es:0]
        cmp al, 80h
        mov al, 13
        jne fail
        mov ax, 0105h                   ; write mode 1: byte 0's latches into byte 1
        call gc
        mov al, [es:0]
        mov [es:1], al
        mov ax, 0005h
        call gc
        mov ax, 0D00h
        mov cx, 8
        xor dx, dx
        int 10h
        cmp al, 5
        mov al, 14
        jne fail
        mov ax, 0300h                   ; set/reset: colour 3 into (7,1) alone
        call gc
        mov ax, 0F01h
        call gc
        mov ax, 0108h
        call gc
        mov al, [es:80]
        mov byte [es:80], 0FFh
        mov ax, 0001h
        call gc
        mov ax, 0FF08h
        call gc
        mov ax, 0D00h
        mov cx, 7
        mov dx, 1
        int 10h
        cmp al, 3
        mov al, 15
        jne fail
        mov ax, 0402h                   ; the map mask: plane 2 only -- (0..7,2) colour 4
        call seq
        mov byte [es:160], 0FFh
        mov ax, 0F02h
        call seq
        mov ax, 1803h                   ; XOR with the latches: 4 becomes 11
        call gc
        mov al, [es:160]
        mov byte [es:160], 0FFh
        mov ax, 0003h
        call gc
        mov ax, 1000h                   ; the attribute palette: colour 1 is white now
        mov bx, 3F01h
        int 10h
        mov ax, 0C01h
        xor bx, bx
        mov cx, 20
        xor dx, dx
        int 10h
        mov ah, 02h                     ; 'A' in yellow at row 3: the 8x16 font
        xor bx, bx
        mov dx, 0300h
        int 10h
        mov ax, 0E41h
        mov bx, 000Eh
        int 10h
        jmp done

; --- mode X: 13h unchained ---------------------------------------------------------------------
mx:     mov ax, 0013h
        int 10h
        mov ax, 0604h                   ; chain-4 off
        call seq
        mov dx, 3D4h
        mov ax, 0014h                   ; doubleword off
        out dx, ax
        mov ax, 0E317h                  ; byte mode
        out dx, ax
        mov ax, 0A000h
        mov es, ax
        mov ax, 0F02h                   ; every plane: clear the lot through the trap
        call seq
        xor di, di
        xor ax, ax
        mov cx, 8000h
        cld
        rep stosw
        mov ax, 0202h                   ; (1,0): plane 1, offset 0
        call seq
        mov byte [es:0], 77
        mov ax, 0402h                   ; (6,3): plane 2, offset 3*80+1
        call seq
        mov byte [es:241], 99
        mov ax, 0F02h
        call seq
        mov dx, 3C8h                    ; DAC 77 green, 99 white
        mov al, 77
        out dx, al
        inc dx
        xor al, al
        out dx, al
        mov al, 63
        out dx, al
        xor al, al
        out dx, al
        dec dx
        mov al, 99
        out dx, al
        inc dx
        mov al, 63
        out dx, al
        out dx, al
        out dx, al
        mov ax, 0104h                   ; read map 1: (1,0) reads back
        call gc
        mov al, [es:0]
        cmp al, 77
        mov al, 21
        jne fail
        mov ax, 0D00h                   ; the BIOS's pixel in mode X
        xor bx, bx
        mov cx, 6
        mov dx, 3
        int 10h
        cmp al, 99
        mov al, 22
        jne fail
        mov dx, 3D4h                    ; start one line down: (6,3) shows at (6,2)
        mov ax, 000Ch
        out dx, ax
        mov ax, 500Dh
        out dx, ax
        mov dx, 3DAh                    ; ...shown from the frame after the next retrace, which takes it:
.out:   in al, dx                       ; out of any retrace the write fell in, into the next, and out
        test al, 8
        jnz .out
.vr:    in al, dx
        test al, 8
        jz .vr
.end:   in al, dx
        test al, 8
        jnz .end
        jmp done

; --- CGA mode 4 --------------------------------------------------------------------------------
m4:     mov ax, 0004h
        int 10h
        mov ax, 0B800h
        mov es, ax
        mov byte [es:0], 0E4h           ; (0..3,0): 3 2 1 0
        mov byte [es:2000h], 0C0h       ; (0,1): 3, the odd lines' half
        mov ax, 0B00h                   ; palette 0 (green, red, brown -- bright)
        mov bx, 0100h
        int 10h
        mov ax, 0B00h                   ; a blue background
        mov bx, 0001h
        int 10h
        mov ax, 0C02h                   ; (4,0) colour 2
        xor bx, bx
        mov cx, 4
        xor dx, dx
        int 10h
        cmp byte [es:1], 80h
        mov al, 31
        jne fail
        jmp done

; --- 40-column text ----------------------------------------------------------------------------
mt:     mov ax, 0001h
        int 10h
        push ds
        mov ax, 40h
        mov ds, ax
        cmp byte [4Ah], 40
        pop ds
        mov al, 41
        jne fail
        mov ah, 0Fh
        int 10h
        cmp ah, 40
        mov al, 42
        jne fail
        mov dx, forty
        mov ah, 09h
        int 21h
        jmp done

forty:  db 'Forty', 13, 10, 'columns$'
rgb:    db 10, 20, 30
rgbin:  db 0, 0, 0
