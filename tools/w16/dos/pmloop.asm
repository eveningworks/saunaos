; pmloop.com -- the DPMI host's stubs reached from translated code (userland/utils/w16/jit16.c's
; host_stub()), for tools/hostchecks/dos16_hostcheck.py, which runs it with the JIT and without and
; wants the same rows. A 16-bit client hooks INT 21h with a handler that chains on by a far JMP to the
; host's stub, as Borland's RTM does, then asks for a file's position (4201h) through a far CALL four
; thousand times -- hot, so translated -- each time latching the PIT, whose count is the instruction
; clock: a BOP counted wrongly in translated code shows in the sum. Then a data selector's base is
; moved by INT 31h 0007h four times and read through in a hot loop after each move: a descriptor
; remembered across the change (jit16.c's memo_of()) shows in that sum. Prints the three sums and ends with 0, or names the step
; that failed and ends with 1.
        bits 16
        org 0x100

PASSES equ 4000
MOVES  equ 4
READS  equ 256

start:
        mov ah, 4Ah                     ; 64 KiB, the rest for the host's data
        mov bx, 1000h
        int 21h
        mov ah, 3Ch                     ; a file to ask the position of
        xor cx, cx
        mov dx, fname
        int 21h
        jc rm_bad
        mov [fh], ax
        mov ax, 1687h
        int 2Fh
        test ax, ax
        jnz rm_bad
        mov [entry], di
        mov [entry + 2], es
        mov bx, si
        mov ah, 48h
        int 21h
        jc rm_bad
        mov es, ax
        xor ax, ax                      ; a 16-bit client
        call far [entry]
        jc rm_bad
        jmp pm

rm_bad:
        mov dx, m_rmfail
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; --- protected mode ---------------------------------------------------------------------------
pm:
        mov ax, 0204h                   ; INT 21h's handler: the host's stub
        mov bl, 21h
        int 31h
        mov [old21], dx
        mov [old21 + 2], cx
        mov ax, 0205h                   ; ours, chaining on to it
        mov bl, 21h
        mov cx, cs
        mov dx, hook21
        int 31h
        jc bad
        mov ax, 4200h                   ; the position it will answer
        mov bx, [fh]
        xor cx, cx
        mov dx, 1234h
        int 21h
        jc bad
        mov word [fn], tell
        mov [fn + 2], cs

        mov word [n], PASSES
.pass:
        call far [fn]
        jc bad
        add [sum], ax
        adc [sum + 2], dx
        xor al, al                      ; counter 0 latched, low byte then high
        out 43h, al
        in al, 40h
        mov ah, al
        in al, 40h
        xchg al, ah
        add [pit], ax
        adc word [pit + 2], 0
        dec word [n]
        jnz .pass

        xor ax, ax                      ; a selector over this program, its base moved below
        mov cx, 1
        int 31h
        jc bad
        mov [msel], ax
        mov ax, 0006h
        mov bx, ds
        int 31h
        jc bad
        mov [base], dx
        mov [base + 2], cx
        mov ax, 0008h
        mov bx, [msel]
        xor cx, cx
        mov dx, 0FFFFh
        int 31h
        jc bad
        mov word [n], MOVES
.move:
        mov dx, [n]                     ; base + (n mod 4) * 16: win's row n mod 4 at win
        and dx, 3
        shl dx, 4
        xor cx, cx
        add dx, [base]
        adc cx, [base + 2]
        mov ax, 0007h
        mov bx, [msel]
        int 31h
        jc bad
        mov cx, READS                   ; read through it until translated, after the change
.read:
        mov es, [msel]
        mov ax, [es:win]
        add [wsum], ax
        adc word [wsum + 2], 0
        loop .read
        dec word [n]
        jnz .move

        mov ax, [sum]
        mov dx, [sum + 2]
        mov di, m_sum + 4
        call hex32
        mov ax, [pit]
        mov dx, [pit + 2]
        mov di, m_pit + 4
        call hex32
        mov ax, [wsum]
        mov dx, [wsum + 2]
        mov di, m_win + 4
        call hex32
        mov dx, m_sum
        mov ah, 9
        int 21h
        mov dx, m_pit
        mov ah, 9
        int 21h
        mov dx, m_win
        mov ah, 9
        int 21h
        mov ah, 3Eh
        mov bx, [fh]
        int 21h
        mov ah, 41h
        mov dx, fname
        int 21h
        mov ax, 4C00h
        int 21h

bad:
        mov dx, m_fail
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

hook21:                                 ; Borland's RTM's shape: on to the old handler by a far JMP
        jmp far [cs:old21]

tell:                                   ; the file's position, through INT 21h
        mov ax, 4201h
        mov bx, [fh]
        xor cx, cx
        xor dx, dx
        int 21h
        retf

hex32:                                  ; DX:AX as eight hex digits at DI
        push ax
        mov ax, dx
        call hex16
        pop ax
hex16:
        mov cx, 4
.d:     rol ax, 4
        mov bx, ax
        and bx, 0Fh
        mov bl, [xdig + bx]
        mov [di], bl
        inc di
        loop .d
        ret

; --- data -------------------------------------------------------------------------------------

m_rmfail db "PMLOOP FAILED in real mode", 13, 10, "$"
m_fail   db "PMLOOP FAILED", 13, 10, "$"
m_sum    db "SUM 00000000", 13, 10, "$"
m_pit    db "PIT 00000000", 13, 10, "$"
m_win    db "WIN 00000000", 13, 10, "$"
fname    db "PMLOOP.TMP", 0
xdig     db "0123456789ABCDEF"
entry    dd 0
old21    dd 0
fn       dd 0
sum      dd 0
pit      dd 0
wsum     dd 0
base     dd 0
fh       dw 0
n        dw 0
msel     dw 0
         align 16
win      dw 1                           ; one word a row: the read sees which row the base put there
         times 7 dw 0
         dw 10h
         times 7 dw 0
         dw 100h
         times 7 dw 0
         dw 1000h
         times 7 dw 0
