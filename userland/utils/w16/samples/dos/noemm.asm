; noemm.asm -- a program that refuses EMM386, as Ultima VII and Comanche do (docs/design/dos-design.md,
; "The Run with HIMEM only offer"): it opens EMMXXXX0, and finding it says so and quits at once, which the
; DOS window answers with its "Run with HIMEM only" strip. Under HIMEM only it finds none, says it runs,
; and ends at a key. Run: w16 /usr/share/w16/dos/noemm.com
; NOEMM W starts as Windows' standard mode does: its start-up broadcast (INT 2Fh 1605h, DX bit 0), and in
; V86 mode with no VCPI, the same refusal -- Windows', which the strip names. (Enhanced mode's broadcast
; our EMM386 answers with a way out of V86 mode.)
        org 100h

        mov al, [80h]
        test al, al
        jz .look
        mov al, [82h]
        and al, 0DFh                    ; upper case
        cmp al, 'W'
        je windows
.look:  mov ax, 3D00h                   ; EMMXXXX0, opened as a file: how a program finds EMM386 by name
        mov dx, device
        int 21h
        jc runs_here
        mov bx, ax
        mov ah, 3Eh
        int 21h
refused:
        mov dx, refuse
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

windows:
        xor bx, bx
        mov es, bx                      ; ES:BX the start-up chain, DS:SI a way out of V86 mode: none yet
        mov ds, bx
        xor si, si
        xor cx, cx                      ; 0: Windows may start
        mov dx, 1                       ; bit 0 set: standard mode, which wants VCPI
        mov di, 030Ah                   ; Windows 3.10
        mov ax, 1605h
        int 2Fh
        mov ax, ds
        or si, ax                       ; 0 when DS:SI is no way out
        push cs
        pop ds
        test cx, cx
        jnz refused                     ; something said no
        smsw ax
        test al, 1
        jz runs_here                    ; real mode
        test si, si
        jz refused                      ; V86 mode and no way out of it

runs_here:
        mov dx, runs
        mov ah, 9
        int 21h
        xor ah, ah                      ; a key
        int 16h
        mov ax, 4C00h
        int 21h

device  db "EMMXXXX0", 0
refuse  db "NOEMM needs the whole machine: please remove EMM386 and run it again.", 13, 10, "$"
runs    db "No EMM386 here: NOEMM runs. Press a key to end.", 13, 10, "$"
