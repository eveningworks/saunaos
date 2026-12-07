; noemm.asm -- a program that refuses EMM386, as Ultima VII and Comanche do (docs/design/dos-design.md,
; "The Run with HIMEM only offer"): it opens EMMXXXX0, and finding it says so and quits at once, which the
; DOS window answers with its "Run with HIMEM only" strip. Under HIMEM only it finds none, says it runs,
; and ends at a key. Run: w16 /usr/share/w16/dos/noemm.com
        org 100h

        mov ax, 3D00h                   ; EMMXXXX0, opened as a file: how a program finds EMM386 by name
        mov dx, device
        int 21h
        jc .none
        mov bx, ax
        mov ah, 3Eh
        int 21h
        mov dx, refuse
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h
.none:  mov dx, runs
        mov ah, 9
        int 21h
        xor ah, ah                      ; a key
        int 16h
        mov ax, 4C00h
        int 21h

device  db "EMMXXXX0", 0
refuse  db "NOEMM needs the whole machine: please remove EMM386 and run it again.", 13, 10, "$"
runs    db "No EMM386 here: NOEMM runs. Press a key to end.", 13, 10, "$"
