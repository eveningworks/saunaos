; v86test.com -- what real mode looks like under the DOS machine's memory manager (cpu16's `v86`,
; dosmach16.c), for tools/hostchecks/dos16_hostcheck.py. The numbers MS-DOS 6.22 gave on the reference
; VM: with EMM386 SMSW reads 0011, IOPL stays 3 through POPF and MOV EAX,CR0 reads 00000011; with HIMEM
; alone 0010, IOPL clears, 00000010. Prints, a line each: whether PSP:2 kept its value through a 4Ah
; shrink (DOS keeps it: DOS/32A reads it after shrinking), SMSW, IOPL after a POPF that clears it, CR0.
; With any command tail it then runs LGDT, as DOS/32A does under HIMEM alone. Ends 0.
        bits 16
        cpu 386
        org 0x100

%macro say 1
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro

start:  mov ax, [2]
        mov [top], ax
        mov bx, 0x1000                  ; 64 KiB kept
        mov ah, 0x4A
        int 21h
        mov ax, [2]
        cmp ax, [top]
        je .kept
        say s_moved
        jmp .msw
.kept:  say s_kept
.msw:   say s_msw
        smsw ax
        call hex4
        say crlf
        say s_iopl
        pushf
        pop ax
        and ah, 0xCF                    ; IOPL 0
        push ax
        popf
        pushf
        pop ax
        shr ax, 12
        and al, 3
        add al, '0'
        mov dl, al
        mov ah, 2
        int 21h
        say crlf
        say s_cr0
        mov eax, cr0
        push eax
        shr eax, 16
        call hex4
        pop eax
        call hex4
        say crlf
        cmp byte [0x80], 0
        je .end
        lgdt [gdtr]
.end:   mov ax, 0x4C00
        int 21h

hex4:   mov cx, 4                       ; AX as four hex digits
.l:     rol ax, 4
        push ax
        and al, 0x0F
        add al, '0'
        cmp al, '9'
        jbe .d
        add al, 7
.d:     mov dl, al
        mov ah, 2
        int 21h
        pop ax
        loop .l
        ret

top     dw 0
gdtr    dw 0, 0, 0
s_kept    db "PSP KEPT", 13, 10, "$"
s_moved   db "PSP MOVED", 13, 10, "$"
s_msw     db "SMSW $"
s_iopl    db "IOPL $"
s_cr0     db "CR0 $"
crlf    db 13, 10, "$"
