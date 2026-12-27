; inherit.com -- which handles a child program gets (userland/utils/w16/dos16.c's child_jft()), for
; tools/hostchecks/dos16_hostcheck.py. Four opens of itself and two of NUL, every other one with the open
; mode's 80h ("private"): 26h's copied PSP has all six, 55h's child PSP and an EXECed copy of this program
; (tail " c") the plain ones alone, DOS's file table marks the private ones, and the parent still reads by
; one after its child has ended.
        bits 16
        org 0x100

        mov sp, stack_top
        cmp byte [82h], 'c'
        je child
        mov bx, 0x100                   ; 4 KiB is ours: the rest is for the child
        mov ah, 4Ah
        int 21h
        mov [block + 4], cs
        mov [block + 8], cs
        mov [block + 12], cs

        mov si, opens
.open:  mov dx, [si]
        mov ax, [si + 2]
        mov bx, [si + 4]
        push si
        mov si, self                    ; 6Ch takes its name from DS:SI
        xor cx, cx
        cmp ah, 6Ch
        jne .go
        mov dx, 1                       ; open it, if it is there
.go:    int 21h
        pop si
        mov dx, s_open
        jc bad
        mov di, [count]
        mov [handles + di], al
        inc word [count]
        add si, 6
        cmp si, opens_end
        jb .open

        mov bx, 20h                     ; two PSPs of DOS's making
        mov ah, 48h
        int 21h
        mov dx, s_open
        jc bad
        mov [seg_], ax
        mov dx, ax
        mov ah, 26h
        int 21h
        mov bp, 0                       ; all of them
        call look
        mov dx, s_26
        jne bad
        mov dx, [seg_]
        add dx, 10h
        mov [seg_], dx
        mov si, 0A000h
        mov ah, 55h
        int 21h
        mov ah, 50h                     ; it became the running program
        mov bx, cs
        int 21h
        mov bp, 1
        call look
        mov dx, s_55
        jne bad

        mov ah, 52h                     ; the private ones' entries: the device word's bit 12
        int 21h
        xor si, si
.mark:  mov al, [handles + si]
        xor ah, ah
        mov di, ax
        mov al, [18h + di]              ; the entry's number
        push es
        push bx
        les bx, [es:bx + 4]
.block: cmp ax, [es:bx + 4]
        jb .here
        sub ax, [es:bx + 4]
        les bx, [es:bx]
        jmp .block
.here:  mov cx, 59
        mul cx
        add bx, ax
        mov ax, [es:bx + 6 + 5]
        pop bx
        pop es
        rol ax, 4                       ; bit 12 in bit 0
        xor ax, si
        test al, 1
        mov dx, s_sft
        jnz bad
        inc si
        cmp si, 6
        jb .mark

        push cs
        pop es
        mov dx, self
        mov bx, block
        mov ax, 4B00h
        int 21h
        mov dx, s_exec
        jc bad
        mov ah, 4Dh
        int 21h
        mov dx, s_child
        test ax, ax
        jnz bad

        xor bh, bh                      ; ours are as they were
        mov bl, [handles + 1]
        mov cx, 1
        mov dx, seg_
        mov ah, 3Fh
        int 21h
        mov dx, s_read
        jc bad
        cmp ax, 1
        jne bad
        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

bad:    mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; ZF: the PSP at [seg_] has our six handles, or with BP 1 the plain ones alone.
look:   mov es, [seg_]
        xor si, si
.next:  mov bl, [handles + si]
        xor bh, bh
        mov al, [18h + bx]              ; ours
        mov cx, si
        and cx, bp
        jz .want
        mov al, 0FFh
.want:  cmp al, [es:18h + bx]
        jne .ret
        inc si
        cmp si, 6
        jne .next
.ret:   ret

; The child: 4400h on handles 5 to 10, which a program's first six opens are; the odd ones are ours alone.
child:  xor si, si
.next:  lea bx, [si + 5]
        mov ax, 4400h
        int 21h
        sbb al, al                      ; CF: no such handle
        xor ax, si
        test al, 1
        jnz .bad
        inc si
        cmp si, 6
        jb .next
        mov ax, 4C00h
        int 21h
.bad:   mov ax, 4C01h
        int 21h

self    db "C:\INHERIT.COM", 0
nul     db "NUL", 0
opens   dw self, 3D00h, 0,  self, 3D80h, 0        ; DX, AX, BX: plain, private, ...
        dw self, 6C00h, 0,  self, 6C00h, 80h
        dw nul, 3D02h, 0,   nul, 3D82h, 0
opens_end:
tail    db 2, " c", 13
block   dw 0, tail, 0, 5Ch, 0, 6Ch, 0   ; the segments filled in
count   dw 0
handles times 6 db 0
seg_    dw 0
s_open  db "INHERIT: an open or an allocation failed", 13, 10, "$"
s_26    db "INHERIT: 26h's PSP has not all the handles", 13, 10, "$"
s_55    db "INHERIT: 55h's child PSP has other handles than the plain ones", 13, 10, "$"
s_sft   db "INHERIT: the file table does not mark the private opens", 13, 10, "$"
s_exec  db "INHERIT: EXEC failed", 13, 10, "$"
s_child db "INHERIT: an EXECed child has other handles than the plain ones", 13, 10, "$"
s_read  db "INHERIT: the parent lost a handle", 13, 10, "$"
s_ok    db "INHERIT OK", 13, 10, "$"
        align 2
        times 256 db 0
stack_top:
