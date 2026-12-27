; sshold.com -- no interrupt between a load of SS and the next instruction, which loads SP
; (tools/hostchecks/dos16_hostcheck.py). It swaps between two stacks with MOV SS, reg, POP SS and
; MOV SS, [mem] while counter 0 interrupts it: a stack's SP names it by its high byte, so its INT 8 handler
; sees a segment with the other's offset as a wrong pair. After 4000 interrupts it prints
; "SSHOLD OK", or ends with 1 when one came in between.
        bits 16
        org 0x100

SP_A    equ 0C0F0h                      ; the stacks: this segment's, and the next 64 KiB's
SP_B    equ 0A0F0h

        cli
        mov ax, cs
        mov [seg_a], ax
        add ax, 1000h
        mov [seg_b], ax
        mov ss, [seg_a]
        mov sp, SP_A
        mov ax, 3508h
        int 21h
        mov [old8], bx
        mov [old8 + 2], es
        mov dx, int8
        mov ax, 2508h
        int 21h
        mov al, 34h                     ; counter 0 at 9.9 kHz, a prime divisor so it lands anywhere in the loop
        out 43h, al
        mov ax, 121
        out 40h, al
        mov al, ah
        out 40h, al
        mov bx, [seg_a]
        mov cx, [seg_b]
        sti
swap:   mov si, [count]                 ; a pass of its own length each interrupt: the timer would fall into
        and si, 15                      ; step with the loop and land on one instruction of it
.pad:   dec si
        jns .pad
        mov ss, cx
        mov sp, SP_B
        push bx
        pop ss
        mov sp, SP_A
        mov ss, [seg_b]
        mov sp, SP_B
        mov ss, bx
        mov sp, SP_A
        cmp word [count], 4000
        jb swap

        cli
        mov al, 36h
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
        cmp word [bad], 0
        mov ax, 4C01h
        jne .end
        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
.end:   int 21h

int8:   push ax                         ; SS's high byte of SP: C0h goes with seg_a, A0h with seg_b
        push bx
        mov ax, ss
        mov bx, sp
        add bx, 20h                     ; back over what was pushed, to the stack's own page
        cmp ax, [cs:seg_a]
        mov al, 0C1h
        je .which
        mov al, 0A1h
.which: cmp bh, al
        je .fine
        inc word [cs:bad]
.fine:  inc word [cs:count]
        mov al, 20h
        out 20h, al
        pop bx
        pop ax
        iret

s_ok    db "SSHOLD OK", 13, 10, "$"
old8    dd 0
seg_a   dw 0
seg_b   dw 0
count   dw 0
bad     dw 0
