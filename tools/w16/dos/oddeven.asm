; oddeven.com -- text mode's memory through odd/even's view at A000 (userland/utils/w16/vgacard16.c's
; is_text_at_a000()), for tools/hostchecks/dos16_hostcheck.py. Mode 3, two cells written at B800; then
; the graphics controller's misc register maps A000's 64 KiB, odd/even still on -- 07h, as WIN386's VDD
; sets it to save a DOS window's text, and 06h -- and the same bytes read there, one written there
; read back at B800 once 0Eh maps it home. Prints "ODDEVEN OK" and ends with 0, or names the step and
; ends with 1.
        bits 16
        org 0x100

start:  mov ax, 0003h
        int 10h
        mov ax, 0B800h
        mov es, ax
        mov word [es:0000h], 1F41h      ; 'A', white on blue
        mov word [es:0FFEh], 2E42h      ; 'B', yellow on green: the page's last cell

        mov word [cur], s_read
        mov al, 07h                     ; A000 64 KiB, odd/even, the graphics bit (VDD's)
        call gc6
        mov ax, 0A000h
        mov es, ax
        cmp word [es:0000h], 1F41h
        jne bad
        cmp word [es:0FFEh], 2E42h
        jne bad

        mov word [cur], s_write
        mov al, 06h                     ; A000 64 KiB, odd/even, text
        call gc6
        mov word [es:0002h], 4E43h      ; 'C', yellow on red
        cmp word [es:0002h], 4E43h
        jne bad
        mov al, 0Eh                     ; B800 again, as mode 3 has it
        call gc6
        mov ax, 0B800h
        mov es, ax
        cmp word [es:0002h], 4E43h
        jne bad
        cmp word [es:0000h], 1F41h
        jne bad

        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

bad:    mov al, 0Eh
        call gc6
        mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

gc6:    mov ah, al                      ; the graphics controller's register 6 from AL
        mov al, 06h
        mov dx, 3CEh
        out dx, ax
        ret

cur     dw 0
s_ok    db "ODDEVEN OK", 13, 10, "$"
s_read  db "ODDEVEN: B800's cells not read at A000", 13, 10, "$"
s_write db "ODDEVEN: a cell written at A000 not at B800", 13, 10, "$"
