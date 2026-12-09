; cputest.com -- the processor a DOS program finds (cpu16.h's cpu386, the program's Processor
; setting), for tools/hostchecks/dos16_hostcheck.py, run once as a 486 and once as a 386. It prints
; what told the two apart then: INT 2Fh 1687h's processor (CL, which DPMI's 0400h repeats) and
; whether EFLAGS' AC bit holds through POPFD, asked often enough for the JIT to translate PUSHFD --
; "DPMI 4 AC 1" on a 486, "DPMI 3 AC 0" on a 386.
; Then the 486's own instructions: BSWAP, XADD and CMPXCHG, each result checked, and "486 OK" --
; a 386 stops at the BSWAP, named as a 486 instruction.
        bits 16
        org 0x100

start:
        mov ax, 1687h                   ; the DPMI host's processor
        int 2Fh
        test ax, ax
        jnz fail
        add cl, '0'
        mov [m_cpu + 5], cl

        xor si, si                      ; AC (bit 18): does a 1 written stay? Asked 100 times, so the
        mov di, 100                     ; JIT translates the probe (50 arrivals) and answers too
.probe: call ac_probe
        add si, ax
        dec di
        jnz .probe
        test si, si
        jz .noac
        cmp si, 100                     ; translated and interpreted must agree
        jne fail
        mov byte [m_cpu + 10], '1'
.noac:
        mov dx, m_cpu
        mov ah, 9
        int 21h

        mov eax, 11223344h              ; a 386 stops here
        bswap eax
        cmp eax, 44332211h
        jne fail
        mov eax, 5                      ; XADD: the sum in the destination, its old value in the source
        mov ebx, 7
        xadd eax, ebx
        cmp eax, 12
        jne fail
        cmp ebx, 5
        jne fail
        mov eax, 12                     ; CMPXCHG: equal, so the source goes in and ZF is set
        mov ebx, 12
        mov ecx, 99
        cmpxchg ebx, ecx
        jne fail
        cmp ebx, 99
        jne fail
        mov dx, m_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

ac_probe:                               ; AX 1 when AC holds a 1, else 0; FLAGS left as found
        pushfd
        pop eax
        mov ecx, eax
        xor eax, 40000h
        push eax
        popfd
        pushfd
        pop eax
        push ecx
        popfd
        xor eax, ecx
        shr eax, 18
        and ax, 1
        ret

fail:
        mov dx, m_fail
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

m_cpu    db "DPMI ? AC 0", 13, 10, "$"
m_ok     db "486 OK", 13, 10, "$"
m_fail   db "FAILED", 13, 10, "$"
