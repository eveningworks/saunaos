; modenest.com -- INT 10h entered again in the middle of a mode set (userland/utils/w16/bios16.c's guest
; half), for tools/hostchecks/dos16_hostcheck.py. Windows 3.11 may switch from one DOS box to another at
; any instruction of it, and every box runs the same ROM: where the first has got to must be in its own
; registers and stack. Mode 3 is set under the single step, each byte its handler sends to a port summed;
; then again with another box's INT 10h -- mode 13h, then 0Fh -- run after so many steps, the BIOS data
; put back as a box's own is. The sums must be the same.
        bits 16
        org 0x100

start:
        xor ax, ax
        mov es, ax
        cli
        mov word [es:1 * 4], step
        mov [es:1 * 4 + 2], cs
        mov word [at_step], 0           ; none: the sum to be
        call mode3
        mov ax, [sum]
        mov dx, [sum + 2]
        mov [want], ax
        mov [want + 2], dx
        cmp word [outs], 500            ; it was seen at all: the DAC alone is 768
        jb bad
        mov si, whens
.next:  lodsw
        test ax, ax
        jz .ok
        mov [at_step], ax
        push si
        call mode3
        pop si
        cmp word [at_step], 0           ; the other box did run
        jne bad
        mov ax, [sum]
        mov dx, [sum + 2]
        cmp ax, [want]
        jne bad
        cmp dx, [want + 2]
        je .next
        jmp bad
.ok:    mov dx, s_ok
        jmp out_
bad:    mov dx, s_bad
out_:   sti
        mov ax, 0003h                   ; the other box's mode is on the card
        int 10h
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

; Mode 3 with the trap flag set from its handler's first instruction on.
mode3:
        mov word [sum], 0
        mov word [sum + 2], 0
        mov word [outs], 0
        mov word [steps], 0
        xor ax, ax
        mov es, ax
        mov ax, 0003h
        pushf                           ; back here as INT would have it
        push cs
        push .back
        pushf
        pop bx
        or bx, 0100h
        push bx
        push word [es:10h * 4 + 2]
        push word [es:10h * 4]
        iret
.back:  ret

; INT 1: the instruction the return address points at is next.
step:
        push bp
        mov bp, sp
        push ax
        push bx
        push ds
        push es
        push cs
        pop ds
        les bx, [bp + 2]
        cmp byte [es:bx], 0EEh          ; out dx, al
        jne .count
        inc word [outs]
        rol dword [sum], 5              ; 32 bits, turned and added to
        xor ah, ah
        mov al, [bp - 2]
        add [sum], ax
        xor [sum + 2], dx
.count: inc word [steps]
        mov ax, [steps]
        cmp ax, [at_step]
        jne .done
        mov word [at_step], 0
        call other
.done:  pop es
        pop ds
        pop bx
        pop ax
        pop bp
        iret

; The other box's two calls, the BIOS data area its own.
other:
        pusha
        push ds
        push es
        push cs
        pop es
        push 40h
        pop ds
        xor si, si
        mov di, bda
        mov cx, 128
        cld
        rep movsw
        mov ax, 0013h
        int 10h
        mov ah, 0Fh
        int 10h
        push 40h
        pop es
        push cs
        pop ds
        mov si, bda
        xor di, di
        mov cx, 128
        rep movsw
        pop es
        pop ds
        popa
        ret

whens   dw 1, 2, 3, 60, 700, 3000, 0    ; after its first host call, and well inside the writes
at_step dw 0
steps   dw 0
outs    dw 0
sum     dd 0
want    dd 0
s_ok    db "MODENEST OK", 13, 10, "$"
s_bad   db "MODENEST: another box's INT 10h changed a mode set half-way through", 13, 10, "$"
bda     times 256 db 0
