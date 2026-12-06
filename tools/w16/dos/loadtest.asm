; loadtest.com -- what a self-decrypting loader asks of the CPU and DOS (Second Reality's), for
; tools/hostchecks/dos16_hostcheck.py. Real mode's single-step trap: INT 1 after each instruction that
; started with TF set -- none after an INT n, whose handler runs with TF clear, one after the POPF
; that clears it; SGDT's table as a 386 holds it after reset; INT 13h answering for no drive; a child
; PSP made with 55h, current at once, ended with 4Ch to the INT 22h address it copied, on the stack
; DOS kept in the parent's PSP at the parent's last call; the timer's interrupt taken at IP 0 of a
; segment, where there is no byte before IP to look at. Prints "LOAD OK" and ends with 0, or ends
; with the number of the check that failed.
        bits 16
        org 0x100

start:  mov ah, 4Ah                      ; 64 KiB kept, the rest free for the child's block
        mov bx, 1000h
        int 21h
        mov ax, 2501h                   ; 1: the trap's count
        mov dx, trap1
        int 21h
        mov word [traps], 0
        pushf
        pop ax
        or ax, 0100h
        push ax
        popf                            ; TF set: no trap after this one
        nop                             ; 1
        nop                             ; 2
        mov ah, 30h                     ; 3
        int 21h                         ; none: TF clear in the handler, its IRET starts with TF clear
        nop                             ; 4
        pushf                           ; 5
        pop ax                          ; 6
        and ax, 0FEFFh                  ; 7
        push ax                         ; 8
        popf                            ; 9: it started with TF set
        nop
        mov al, 1
        cmp word [traps], 9
        jne fail

        sgdt [gdtr]                     ; 2: GDTR limit FFFFh, base 0
        mov al, 2
        cmp word [gdtr], 0FFFFh
        jne fail
        cmp dword [gdtr + 2], 0
        jne fail

        mov ah, 08h                     ; 3: no drive 80h, CF set
        mov dl, 80h
        int 13h
        mov al, 3
        jnc fail

        mov ah, 62h                     ; 4: a child PSP current at once
        int 21h
        mov [parent], bx
        mov ah, 48h
        mov bx, 10h
        int 21h
        mov bl, 4
        jc failbl
        mov [child], ax
        mov ax, 2522h                   ; the end's address, copied into the child's PSP
        mov dx, back
        int 21h
        mov dx, [child]
        mov si, dx
        add si, 10h
        mov ah, 55h
        int 21h                         ; the parent's last call: its SS:SP kept
        mov [savesp], sp
        mov ah, 62h
        int 21h
        mov al, 4
        cmp bx, [child]
        jne fail
        mov ax, 4C00h                   ; the child's end
        int 21h
        mov al, 5
        jmp fail

back:   mov ax, cs                      ; 6: the parent's stack, the parent current
        mov ds, ax
        mov al, 6
        cmp sp, [savesp]
        jne fail
        mov ah, 62h
        int 21h
        mov al, 7
        cmp bx, [parent]
        jne fail

        mov ax, 3508h                   ; 8: three ticks taken while spinning at a segment's offset 0
        int 21h
        mov [old8], bx
        mov [old8 + 2], es
        mov ax, 2508h
        mov dx, tick8
        int 21h
        mov ax, cs
        add ax, ((spin - $$) >> 4) + 10h
        push ax
        push word 0
        sti
        retf                            ; to spin, its offset 0; tick8 brings it back to back8
back8:  mov ax, 2508h
        lds dx, [old8]
        int 21h
        push cs
        pop ds
        mov al, 8
        cmp word [ticks], 3
        jb fail

        mov dx, m_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

failbl: mov al, bl
fail:   mov ah, 4Ch
        int 21h

trap1:  inc word [cs:traps]
        iret

tick8:  push ax                         ; the third tick returns to back8 rather than to spin
        mov al, 20h
        out 20h, al
        inc word [cs:ticks]
        cmp word [cs:ticks], 3
        jb .on
        push bp
        mov bp, sp
        mov word [bp + 4], back8
        mov [bp + 6], cs
        pop bp
.on:    pop ax
        iret

        align 16
spin:   jmp short spin

m_ok    db "LOAD OK", 13, 10, "$"
traps   dw 0
parent  dw 0
child   dw 0
savesp  dw 0
ticks   dw 0
old8    dd 0
gdtr    times 6 db 0
