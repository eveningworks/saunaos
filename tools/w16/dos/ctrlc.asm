; ctrlc.com -- how DOS treats a program's Ctrl-C handler, for
; tools/hostchecks/dos16_hostcheck.py, as MS-DOS 4.0's CTRLC.ASM (CNTCHAND)
; and EXEC.ASM have it. Run as " t: c:" with the keys ^C a ^C b ^C:
;   - it starts with AX = BX = 00FFh: its first FCB names T:, a drive DOS
;     lacks, its second C:, which it has
;   - an INT 23h handler that IRETs: the call runs again with the registers
;     the handler left -- 01h made 08h, so the 'a' is read and not echoed --
;     and SP as it was
;   - one that returns with CLC; RETF: DOS drops the flags word left on the
;     stack and runs the call again ('b'), SP as it was
;   - itself as a child (the tail " x", FCB 2 on T:), which starts with
;     AX = BX = FF00h, hooks a handler that returns with STC; RETF, and is
;     ended by DOS as Ctrl-C: 4Dh gives the parent 0100h
; then "CTRLC OK" and ends with 0; a step that fails names itself and ends
; with 1.
        bits 16
        org 0x100

        mov [ax0], ax
        mov [bx0], bx
        mov sp, stack_top
        cmp byte [0x82], 'x'
        je child

        mov dx, s_start                 ; the first FCB T: (none), the second C:
        cmp word [ax0], 00FFh
        jne bad
        cmp word [bx0], 00FFh
        jne bad
        mov ah, 4Ah                     ; keep 4 KiB: the rest is for the child
        mov bx, 0x100
        int 21h
        mov dx, s_shrink
        jc bad

        mov ax, 2523h                   ; IRET: the call again, with the handler's AH
        mov dx, h_iret
        int 21h
        mov [sp0], sp
        mov ah, 01h
        int 21h
        mov dx, s_iret
        cmp sp, [sp0]
        jne bad
        cmp al, 'a'
        jne bad
        cmp byte [hits], 1
        jne bad

        mov ax, 2523h                   ; CLC; RETF: the flags word dropped, the call again
        mov dx, h_clc
        int 21h
        mov ah, 08h
        int 21h
        mov dx, s_clc
        cmp sp, [sp0]
        jne bad
        cmp al, 'b'
        jne bad
        cmp byte [hits], 2
        jne bad

        mov [pblock + 4], cs            ; STC; RETF in the child: DOS ends it as Ctrl-C
        mov [pblock + 8], cs
        mov [pblock + 12], cs
        mov ax, 4B00h
        mov dx, self
        mov bx, pblock
        push cs
        pop es
        int 21h
        mov dx, s_exec
        jc bad
        mov ah, 4Dh
        int 21h
        mov dx, s_end
        cmp ax, 0100h
        jne bad
        mov dx, s_ok
        call puts
        mov ax, 4C00h
        int 21h

child:  mov dx, s_child                 ; the first FCB a name (the current drive), the second T:
        cmp word [ax0], 0FF00h
        jne bad
        cmp word [bx0], 0FF00h
        jne bad
        mov ax, 2523h
        mov dx, h_stc
        int 21h
        mov ah, 08h
        int 21h
        mov dx, s_stc                   ; still here: the STC was not an end
        jmp bad

h_iret: inc byte [cs:hits]
        mov ah, 08h
        iret
h_clc:  inc byte [cs:hits]
        clc
        retf
h_stc:  stc
        retf

bad:    call puts
        mov ax, 4C01h
        int 21h

puts:   mov si, dx                      ; the 0-ended string at DS:DX, and a new line
.next:  lodsb
        test al, al
        jz .end
        mov dl, al
        mov ah, 02h
        int 21h
        jmp .next
.end:   mov dl, 13
        mov ah, 02h
        int 21h
        mov dl, 10
        mov ah, 02h
        int 21h
        ret

ax0:    dw 0
bx0:    dw 0
sp0:    dw 0
hits:   db 0
self:   db "CTRLC.COM", 0
ctail:  db 2, " x", 13
fcb1:   db 0, "X          ", 0, 0, 0, 0
fcb2:   db 20, "           ", 0, 0, 0, 0
pblock: dw 0, ctail, 0, fcb1, 0, fcb2, 0
s_start: db "FAIL: the first program's AX/BX", 0
s_shrink: db "FAIL: 4Ah", 0
s_iret: db "FAIL: IRET", 0
s_clc:  db "FAIL: CLC RETF", 0
s_exec: db "FAIL: EXEC", 0
s_end:  db "FAIL: the child's end is not Ctrl-C", 0
s_child: db "FAIL: the child's AX/BX", 0
s_stc:  db "FAIL: STC RETF went on", 0
s_ok:   db "CTRLC OK", 0

        align 2
        times 256 db 0
stack_top:
