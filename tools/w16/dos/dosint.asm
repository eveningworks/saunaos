; dosint.com -- the DOS internals Windows 3.11's enhanced mode reads (dos16.c, dosdpmi16.c, pc16.c), for
; tools/hostchecks/dos16_hostcheck.py: a call past MS-DOS's last (DCh, Novell's) answers AL=00h and leaves
; CF as it was (DISP.ASM's BADCALL); 5F02h with no redirector is "invalid function"; DOSMGR's callouts
; (INT 2Fh 1607h BX=0015h) are answered as DOSBox answers them; 52h's list of lists lies at 26h of the
; segment it names (WIN386 finds it there and ignores BX), its SFT two blocks of 5 and 25, the FCBs'
; block at 1Ah an empty one (VSHARE walks it as Windows exits), and three opens of CON take three
; entries named CON with a count of 1 each, gone again when closed; its CDS
; has C:'s folder, "physical", the backslash at 2, and follows a CHDIR; the keyboard controller answers
; 20h with the command byte 60h wrote and AAh with 55h (WIN386's keyboard driver polls for them), and
; raises no IRQ 1 for 20h's answer while ADh has the keyboard off; and a
; program with maxalloc 0 (LOADHI.COM) is loaded at the top of its block. Prints "DOSINT OK" and ends
; with 0, or names the step that failed and ends with 1. First, INT 1, 3 and 4 point at an IRET in
; IO.SYS's segment 0070h, not the BIOS's F000h: Redguard reads their words through a NULL pointer.
        bits 16
        cpu 386
        org 0x100

        mov ah, 4Ah                     ; 64 KiB: the rest for LOADHI.COM
        mov bx, 1000h
        int 21h

        mov dx, s_intret                ; INT 1, 3 and 4 at an IRET in IO.SYS's 0070h (MSINIT.ASM)
        xor ax, ax
        mov es, ax
        cmp word [es:1 * 4 + 2], 70h
        jne bad
        cmp word [es:3 * 4 + 2], 70h
        jne bad
        cmp word [es:4 * 4 + 2], 70h
        jne bad
        mov si, sp
        int 4
        cmp si, sp
        jne bad

        mov dx, s_badcall               ; past 6Ch: AL 00h, the flags as they were
        stc
        mov ax, 0DC55h
        int 21h
        jnc bad
        cmp ax, 0DC00h
        jne bad

        mov dx, s_5f                    ; no redirector: invalid function
        mov ax, 5F02h
        xor bx, bx
        int 21h
        jnc bad
        cmp ax, 1
        jne bad

        mov dx, s_dosmgr                ; DOSMGR's: CX=0 asks, CX=1 sets the patches
        mov ax, 1607h
        mov bx, 15h
        xor cx, cx
        int 2Fh
        cmp cx, 1
        jne bad
        cmp dx, 50h
        jne bad
        cmp bx, 60h
        jne bad
        mov ax, es
        cmp ax, 50h
        jne bad
        mov ax, 1607h
        mov bx, 15h
        mov cx, 1
        mov dx, 1Fh
        int 2Fh
        cmp ax, 0B97Ch
        jne bad
        cmp dx, 0A2ABh
        jne bad
        cmp bx, 16h
        jne bad

        mov dx, s_lol                   ; at 26h; the SFT's two blocks, the FCBs' one
        mov ah, 52h
        int 21h
        cmp bx, 26h
        jne bad
        mov [lol], bx
        mov [lol + 2], es
        les di, [es:bx + 4]
        cmp word [es:di + 4], 5
        jne bad
        mov [sft1], di
        mov [sft1 + 2], es
        les di, [es:di]
        cmp di, 0FFFFh
        je bad
        cmp word [es:di + 4], 25
        jne bad
        cmp word [es:di], 0FFFFh
        jne bad
        mov [sft2], di
        mov [sft2 + 2], es
        les bx, [lol]                   ; 1Ah: the FCBs' block, an end and no entries (VSHARE's
        les di, [es:bx + 1Ah]           ; exit walks it)
        cmp word [es:di + 4], 0
        jne bad
        cmp word [es:di], 0FFFFh
        jne bad
        cmp word [es:di + 2], 0FFFFh
        jne bad

        mov dx, s_sft                   ; three opens of CON: three entries
        xor si, si
.open:  push dx
        mov dx, con
        mov ax, 3D02h
        int 21h
        pop dx
        jc bad
        mov bx, ax
        mov [hnd + si], ax
        les di, [ds:34h]                ; the JFT's byte for it
        mov al, [es:di + bx]
        shr si, 1
        mov [jbyte + si], al
        shl si, 1
        call entry
        jc bad
        cmp word [es:di], 1
        jne bad
        push si
        mov si, conname
        add di, 20h
        mov cx, 11
        repe cmpsb
        pop si
        jne bad
        add si, 2
        cmp si, 6
        jb .open
        mov al, [jbyte]
        cmp al, [jbyte + 1]
        je bad
        cmp al, [jbyte + 2]
        je bad
        mov al, [jbyte + 1]
        cmp al, [jbyte + 2]
        je bad
        xor si, si
.close: mov bx, [hnd + si]
        mov ah, 3Eh
        int 21h
        jc bad
        add si, 2
        cmp si, 6
        jb .close
        mov al, [jbyte]
        call entry
        cmp word [es:di], 0
        jne bad

        mov dx, s_cds                   ; C:'s entry, then after a CHDIR
        call cds_c
        cmp word [es:di], ":" << 8 | "C"
        jne bad
        cmp byte [es:di + 2], "\"
        jne bad
        cmp word [es:di + 43h], 4000h
        jne bad
        cmp word [es:di + 4Fh], 2
        jne bad
        push dx
        mov ah, 39h
        mov dx, dname
        int 21h                         ; there already from a run before: no matter
        mov ah, 3Bh
        mov dx, dname
        int 21h
        pop dx
        jc bad
        call cds_c
        mov si, dfull
        mov cx, dfull_len
        repe cmpsb
        pushf
        push dx
        mov ah, 3Bh
        mov dx, root
        int 21h
        mov ah, 3Ah
        mov dx, dname
        int 21h
        pop dx
        popf
        jne bad

        mov dx, s_kbc                   ; the 8042: its command byte through 60h and 20h, AAh's self-test
        in al, 21h
        mov [imr], al
        or al, 2                        ; IRQ 1 off while its answers come
        out 21h, al
        cli
        mov al, 60h
        out 64h, al
        mov al, 44h                     ; no IRQ 1 from the controller
        out 60h, al
        mov al, 20h
        out 64h, al
        call obf
        jc .kbad
        in al, 60h
        cmp al, 44h
        jne .kbad
        mov al, 0AAh
        out 64h, al
        call obf
        jc .kbad
        in al, 60h
        cmp al, 55h
        jne .kbad
        mov al, 60h                     ; IRQ 1 on, the keyboard off (ADh): 20h's answer raises no IRQ 1 --
        out 64h, al                     ; WIN386's keyboard driver polls for it so, and an IRQ 1 for a byte
        mov al, 55h                     ; it already read is left unanswered, masked for good
        out 60h, al
        mov al, 20h
        out 64h, al
        call obf
        jc .kbad
        mov al, 0Ah                     ; the IRR, before the byte goes
        out 20h, al
        in al, 20h
        mov ah, al
        in al, 60h
        test ah, 2
        jnz .kbad
        cmp al, 55h
        jne .kbad
        mov al, 60h                     ; the BIOS's command byte back
        out 64h, al
        mov al, 47h
        out 60h, al
        mov al, [imr]
        out 21h, al
        sti
        jmp .kok
.kbad:  mov al, [imr]
        out 21h, al
        sti
        jmp bad
.kok:

        mov dx, s_high                  ; maxalloc 0: loaded at the top of its block
        mov [pblock + 4], cs
        mov [pblock + 8], cs
        mov [pblock + 12], cs
        push dx
        mov dx, lhname
        mov bx, pblock
        mov ax, 4B00h
        int 21h
        pop dx
        jc bad
        mov ah, 4Dh
        int 21h
        cmp al, 42
        jne bad

        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

bad:    mov ah, 9                       ; DX names the step
        int 21h
        mov ax, 4C01h
        int 21h

; AL an SFT entry's number: ES:DI the entry, in the first block (0-4) or the second; CF past both.
entry:  push ax
        movzx ax, al
        cmp ax, 30
        jae .no
        les di, [sft1]
        cmp ax, 5
        jb .in
        les di, [sft2]
        sub ax, 5
.in:    imul ax, ax, 3Bh
        add di, 6
        add di, ax
        pop ax
        clc
        ret
.no:    pop ax
        stc
        ret

; ES:DI C:'s entry in the CDS.
cds_c:  les di, [lol]
        les di, [es:di + 16h]
        add di, 2 * 58h
        ret

; The output buffer full (64h bit 0), or CF after a long wait.
obf:    mov cx, 0FFFFh
.w:     in al, 64h
        test al, 1
        jnz .y
        loop .w
        stc
        ret
.y:     clc
        ret

lol     dd 0
sft1    dd 0
sft2    dd 0
hnd     dw 0, 0, 0
jbyte   db 0, 0, 0
imr     db 0
con     db "CON", 0
conname db "CON        "
dname   db "CDSDIR", 0
root    db "\", 0
dfull   db "C:\CDSDIR", 0
dfull_len equ $ - dfull
lhname  db "LOADHI.COM", 0
ltail   db 0, 13
pblock  dw 0, ltail, 0, 5Ch, 0, 6Ch, 0
s_ok      db "DOSINT OK$"
s_intret  db "FAIL INT 1, 3 and 4 in segment 0070h$"
s_badcall db "FAIL a call past 6Ch$"
s_5f      db "FAIL 5F02h$"
s_dosmgr  db "FAIL DOSMGR's callouts$"
s_lol     db "FAIL the list of lists and the SFT's and FCBs' blocks$"
s_sft     db "FAIL an SFT entry for each open$"
s_cds     db "FAIL the CDS$"
s_kbc     db "FAIL the keyboard controller$"
s_high    db "FAIL a program loaded high$"
