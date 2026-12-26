; gustest.com -- a Gravis Ultrasound driven by its registers (userland/utils/w16/gus16.c), for
; tools/hostchecks/dos16_hostcheck.py, which reads the lines and measures what it played. The tail's
; first letter runs one part: D (ULTRASND, ULTRADIR, 2XAh's read-back, the card's memory at both its
; ends), P (an 8-bit loop poked in, 441 Hz in the middle, faded by a volume ramp), L (a 16-bit loop
; by DMA into the second 256 KiB, 32 voices, hard left) or I (timer 1's interrupts against the clock,
; then a voice's end and, once the interrupt latch opens again, a ramp's by register 8Fh). Ends with 0, or the number of the check that failed.
        bits 16
        org 0x100

%macro say 1
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro
%macro g8 2                             ; an 8-bit register
        mov al, %1
        mov ah, %2
        call reg8
%endmacro
%macro g16 2                            ; a 16-bit one
        mov al, %1
        mov bx, %2
        call reg16
%endmacro

start:  mov ax, 350Dh                   ; IRQ 5
        int 21h
        mov [old], bx
        mov [old + 2], es
        push ds
        pop es
        mov dx, isr
        mov ax, 250Dh
        int 21h
        in al, 21h
        mov [mask], al
        and al, 0DFh
        out 21h, al
        g8 4Ch, 0                       ; reset, then running with its output and interrupts on
        g8 4Ch, 1
        g8 4Ch, 7
        mov al, [82h]
        and al, 0DFh
        cmp al, 'P'
        je part_p
        cmp al, 'L'
        je part_l
        cmp al, 'I'
        je part_i

; --- D: finding it ---------------------------------------------------------------------------
        mov si, v_snd
        call env
        mov si, v_dir
        call env
        mov byte [code], 1
        mov dx, 248h
        mov al, 0A5h
        out dx, al
        mov dx, 24Ah
        in al, dx
        cmp al, 0A5h
        jne fail
        mov byte [code], 2              ; the first byte and the last
        xor ax, ax
        xor bx, bx
        mov cl, 5Ah
        call poke
        mov ax, 0FFFFh
        mov bx, 0Fh
        mov cl, 0C3h
        call poke
        xor ax, ax
        xor bx, bx
        call peek
        cmp al, 5Ah
        jne fail
        mov ax, 0FFFFh
        mov bx, 0Fh
        call peek
        cmp al, 0C3h
        jne fail
        say m_ok
        jmp done

; --- P: 8-bit, poked ----------------------------------------------------------------------------
part_p: xor di, di
.fill:  mov ax, di                      ; a square of 100 samples at 8000h
        add ax, 8000h
        xor bx, bx
        mov cl, 60h
        cmp di, 50
        jb .put
        mov cl, 0A0h
.put:   call poke
        inc di
        cmp di, 102                     ; and the two the last ones are blended with
        jb .fill
        g8 0Eh, 0CDh                    ; 14 voices: 44100 Hz
        mov dx, 342h
        mov al, 2
        out dx, al
        g16 01h, 0400h                  ; a sample a frame
        g16 02h, 0100h                  ; from 8000h
        g16 03h, 0
        g16 04h, 0100h                  ; to 8064h
        g16 05h, 0C800h
        g16 0Ah, 0100h
        g16 0Bh, 0
        g8 0Ch, 7
        g16 09h, 0F000h
        g8 0Dh, 3
        g8 00h, 08h                     ; round and round
        mov cx, 4
        call ticks
        g8 06h, 3Fh                     ; down, as fast as it goes
        g8 07h, 04h
        g8 08h, 0F0h
        g8 0Dh, 40h
        mov cx, 2
        call ticks
        mov byte [code], 3
        g8 0Dh, 0C0h                    ; (its pending bit is not a program's to set)
        mov al, 8Dh
        call rd8
        and al, 80h
        jnz fail
        say m_ok
        jmp done

; --- L: 16-bit, by DMA ----------------------------------------------------------------------------
part_l: mov di, buf                     ; a square of +-12000, 204 bytes of it
        mov cx, 102
        xor bx, bx
.wave:  mov ax, 12000
        cmp bx, 50
        jb .w
        neg ax
        cmp bx, 100
        jb .w
        neg ax
.w:     stosw
        inc bx
        loop .wave
        mov al, 7                       ; channel 3, memory to the card
        out 0Ah, al
        mov al, 0Bh
        out 0Bh, al
        out 0Ch, al
        mov ax, ds
        mov bx, ax
        shl ax, 4
        shr bx, 12
        add ax, buf
        adc bx, 0
        out 06h, al
        mov al, ah
        out 06h, al
        mov al, bl
        out 82h, al
        mov al, 203
        out 07h, al
        xor al, al
        out 07h, al
        mov al, 3
        out 0Ah, al
        g16 42h, 4000h                  ; to 40000h: the second bank
        g8 41h, 21h
        mov byte [code], 4
        mov cx, 2
        call ticks
        cmp byte [tc], 1                ; one interrupt, and one terminal count
        jne fail
        mov byte [code], 5
        xor ax, ax                      ; the first word is there, as it was
        mov bx, 4
        call peek
        cmp al, 0E0h
        jne fail
        mov ax, 1
        mov bx, 4
        call peek
        cmp al, 2Eh
        jne fail
        g8 0Eh, 0DFh                    ; 32 voices: 19294 Hz
        mov dx, 342h
        mov al, 31
        out dx, al
        g16 01h, 0925h
        g16 02h, 0800h                  ; the bank's bits, and words within it
        g16 03h, 0
        g16 04h, 0800h
        g16 05h, 0C800h
        g16 0Ah, 0800h
        g16 0Bh, 0
        g8 0Ch, 0
        g16 09h, 0F000h
        g8 0Dh, 3
        g8 00h, 0Ch
        mov cx, 4
        call ticks
        g8 00h, 3
        g16 09h, 0
        say m_ok
        jmp done

; --- I: interrupts --------------------------------------------------------------------------------
part_i: mov byte [code], 6
        xor ax, ax
        int 1Ah
        mov [t0], dx
.edge:  xor ax, ax                      ; from a tick's start
        int 1Ah
        cmp dx, [t0]
        je .edge
        mov [t0], dx
        g8 46h, 131                     ; 125 x 80 microseconds
        g8 45h, 4
        mov dx, 248h
        mov al, 4
        out dx, al
        mov dx, 249h
        mov al, 1
        out dx, al
.wait:  xor ax, ax
        int 1Ah
        sub dx, [t0]
        cmp dx, 40
        ja fail
        cmp word [t1n], 55              ; 550 ms: ten ticks
        jb .wait
        mov byte [code], 7
        sub dx, 10
        cmp dx, 1
        ja fail
        g8 45h, 0
        mov dx, 249h
        xor al, al
        out dx, al
        g8 0Eh, 0CDh
        mov dx, 342h                    ; voice 3 runs 1000 samples and stops
        mov al, 3
        out dx, al
        g16 01h, 0400h
        g16 02h, 0
        g16 03h, 0
        g16 04h, 0007h
        g16 05h, 0D000h
        g16 0Ah, 0
        g16 0Bh, 0
        g8 00h, 20h
        mov cx, 2
        call ticks
        mov dx, 240h                    ; the interrupt latch shut: what comes now waits for it
        mov al, 3
        out dx, al
        mov dx, 342h                    ; voice 5's volume climbs
        mov al, 5
        out dx, al
        g8 06h, 3Fh
        g8 07h, 04h
        g8 08h, 0F0h
        g16 09h, 0400h
        g8 0Dh, 20h
        mov cx, 2
        call ticks
        mov dx, 240h
        mov al, 0Bh
        out dx, al
        mov cx, 1
        call ticks
        say m_irq
        mov si, src
        mov cx, [nsrc]
        jcxz .none
.show:  lodsb
        call hexb
        loop .show
.none:  say m_crlf
        jmp done

done:   mov byte [code], 0
        jmp quit
fail:   say m_bad
quit:   g8 4Ch, 0
        mov al, [mask]
        out 21h, al
        push ds
        lds dx, [old]
        mov ax, 250Dh
        int 21h
        pop ds
        mov al, [code]
        mov ah, 4Ch
        int 21h

; IRQ 5: every event the status port shows, until it shows none.
isr:    push ax
        push bx
        push dx
        push ds
        push cs
        pop ds
.more:  mov dx, 246h
        in al, dx
        test al, 04h
        jz .t2
        inc word [t1n]
        mov dx, 343h
        mov al, 45h
        out dx, al
        mov dx, 345h
        xor al, al
        out dx, al
        mov al, 4
        out dx, al
        jmp .more
.t2:    test al, 80h
        jz .v
        mov dx, 343h
        mov al, 41h
        out dx, al
        mov dx, 345h
        in al, dx
        test al, 40h
        jz .more
        inc byte [tc]
        jmp .more
.v:     test al, 60h
        jz .end
        mov dx, 343h
        mov al, 8Fh
        out dx, al
        mov dx, 345h
        in al, dx
        mov bx, [nsrc]
        cmp bx, 8
        jae .more
        mov [src + bx], al
        inc word [nsrc]
        jmp .more
.end:   mov al, 20h
        out 20h, al
        pop ds
        pop dx
        pop bx
        pop ax
        iret

reg8:   push dx
        cli
        mov dx, 343h
        out dx, al
        mov dx, 345h
        mov al, ah
        out dx, al
        sti
        pop dx
        ret
reg16:  push dx
        cli
        mov dx, 343h
        out dx, al
        inc dx
        mov ax, bx
        out dx, ax
        sti
        pop dx
        ret
rd8:    mov dx, 343h
        out dx, al
        mov dx, 345h
        in al, dx
        ret
; The card's byte at BX:AX set to CL, or read into AL.
addr:   push ax
        push bx
        mov bx, ax
        mov al, 43h
        call reg16
        pop bx
        mov al, 44h
        mov ah, bl
        call reg8
        pop ax
        mov dx, 347h
        ret
poke:   call addr
        mov al, cl
        out dx, al
        ret
peek:   call addr
        in al, dx
        ret
; CX of the BIOS's ticks.
ticks:  push cx
        xor ax, ax
        int 1Ah
        pop cx
        mov bx, dx
.t:     push cx
        push bx
        xor ax, ax
        int 1Ah
        pop bx
        pop cx
        cmp dx, bx
        je .t
        mov bx, dx
        loop .t
        ret
; The environment's variable SI names ("X=", a 0), printed with its value on a line; or "none".
env:    mov dx, si
        push si
.pn:    lodsb
        test al, al
        jz .named
        mov dl, al
        mov ah, 2
        int 21h
        jmp .pn
.named: pop si
        push es
        mov es, [2Ch]
        xor di, di
.var:   cmp byte [es:di], 0
        je .no
        push si
        push di
.cmp:   lodsb
        test al, al
        jz .hit
        scasb
        je .cmp
        pop di
        pop si
.skip:  inc di
        cmp byte [es:di - 1], 0
        jne .skip
        jmp .var
.hit:   add sp, 4
.val:   mov dl, [es:di]
        inc di
        test dl, dl
        jz .out
        mov ah, 2
        int 21h
        jmp .val
.no:    say m_none
.out:   pop es
        say m_crlf
        ret
hexb:   push ax
        mov dl, ' '
        mov ah, 2
        int 21h
        pop ax
        push ax
        shr al, 4
        call .d
        pop ax
        and al, 15
.d:     add al, '0'
        cmp al, '9'
        jbe .p
        add al, 7
.p:     mov dl, al
        mov ah, 2
        int 21h
        ret

v_snd:  db "ULTRASND=", 0
v_dir:  db "ULTRADIR=", 0
m_none: db "none$"
m_ok:   db "GUS OK", 13, 10, "$"
m_bad:  db "GUS BAD", 13, 10, "$"
m_irq:  db "IRQ$"
m_crlf: db 13, 10, "$"
code:   db 0
mask:   db 0
tc:     db 0
old:    dd 0
t0:     dw 0
t1n:    dw 0
nsrc:   dw 0
src:    times 8 db 0
        align 2
buf:    times 204 db 0
