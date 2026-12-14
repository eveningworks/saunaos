; emmref.com -- a program that refuses EMM386, as Ultima VII's MAINMENU.EXE does, for
; tools/hostchecks/dos16_hostcheck.py's check of the "Run with HIMEM only" offer (dos16_refused_emm()).
; By its command tail's first letter:
;   (none)  opens EMMXXXX0; found, prints "REMOVE EMM386" and ends 1 at once -- the refusal; not found
;           (NOEMS, HIMEM only), prints "NO EMS" and ends 0
;   C       the wrapper: runs EMMREF.COM beside it with no tail, prints "WRAPPER" and ends 0 -- as
;           ULTIMA7.COM ends 0 after its child refused, so only the CHILD's end can tell
;   E       opens EMMXXXX0, then calls INT 67h (it uses EMS): "EMS USED", ends 0 -- no refusal
;   W       opens EMMXXXX0, waits 6 seconds of BIOS ticks, prints "LATE" and ends 1 -- too slow to be one
;   L       LGDT, as an unreal-mode memory manager starts: stopped under EMM386, taken under HIMEM only
;   B       Windows' start-up broadcast (INT 2Fh 1605h) for standard mode, as DOSX sends it: with no
;           answer (CX 0) in V86 mode (SMSW's PE), prints "CANNOT RUN WINDOWS" and ends 1, as Windows
;           quits under a memory manager with no VCPI (ours answers only enhanced mode's, emmwin.asm);
;           in real mode, "WINDOWS STARTS", ends 0
        bits 16
        org 0x100

        mov al, [0x80]
        test al, al
        jz refuse
        mov al, [0x82]
        and al, 0xDF                    ; upper case
        cmp al, 'C'
        je wrapper
        cmp al, 'E'
        je uses
        cmp al, 'W'
        je late
        cmp al, 'L'
        je switch
        cmp al, 'B'
        je broadcast

refuse: call open_emm
        jc .none
        mov dx, s_remove
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h
.none:  mov dx, s_noems
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

wrapper:
        mov bx, 0x1000 / 16             ; keep 4 KiB: the rest is for the child
        mov ah, 4Ah
        int 21h
        mov [pblock + 4], cs
        mov [pblock + 8], cs
        mov [pblock + 12], cs
        mov ax, 4B00h
        mov dx, self
        mov bx, pblock
        push cs
        pop es
        int 21h
        push cs
        pop ds
        mov dx, s_wrapper
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

uses:   call open_emm
        mov ah, 40h                     ; EMS's status: a program that uses it
        int 67h
        mov dx, s_used
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

late:   call open_emm
        xor ah, ah
        int 1Ah
        mov si, dx                      ; the tick count's low word
.wait:  sti
        hlt
        xor ah, ah
        int 1Ah
        mov ax, dx
        sub ax, si
        cmp ax, 110                     ; 18.2 a second: 6 seconds
        jb .wait
        mov dx, s_late
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

broadcast:
        xor bx, bx
        mov es, bx                      ; ES:BX the start-up chain: none yet
        mov ds, bx                      ; DS:SI a way out of V86 mode: none yet
        xor si, si
        xor cx, cx                      ; 0: Windows may start
        mov dx, 1                       ; bit 0 set: standard mode, which wants VCPI
        mov di, 030Ah                   ; Windows 3.10
        mov ax, 1605h
        int 2Fh
        mov ax, ds
        or si, ax                       ; SI 0 when DS:SI is no way out
        push cs
        pop ds
        test cx, cx
        jnz .no                         ; something said no
        smsw ax
        test al, 1
        jz .yes                         ; real mode: Windows' own V86 monitor can start
        test si, si                     ; ...V86 mode: only with a way out of it
        jnz .yes
.no:    mov dx, s_nowin
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h
.yes:   mov dx, s_win
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

switch: lgdt [gdtr]
        mov ax, 4C00h
        int 21h

; EMMXXXX0 opened and closed: CF set when it is not there.
open_emm:
        mov ax, 3D00h
        mov dx, s_dev
        int 21h
        jc .out
        mov bx, ax
        mov ah, 3Eh
        int 21h
        clc
.out:   ret

s_dev     db "EMMXXXX0", 0
self      db "EMMREF.COM", 0
s_remove  db "REMOVE EMM386", 13, 10, "$"
s_noems   db "NO EMS", 13, 10, "$"
s_wrapper db "WRAPPER", 13, 10, "$"
s_used    db "EMS USED", 13, 10, "$"
s_late    db "LATE", 13, 10, "$"
s_nowin   db "CANNOT RUN WINDOWS", 13, 10, "$"
s_win     db "WINDOWS STARTS", 13, 10, "$"
tail      db 0, 13
gdtr      dw 7
          dd 0
pblock    dw 0                          ; the environment: the parent's
          dw tail, 0                    ; the tail, its segment filled in
          dw 0x5C, 0                    ; FCB 1
          dw 0x6C, 0                    ; FCB 2
