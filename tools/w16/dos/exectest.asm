; exectest.com -- EXEC (INT 21h 4Bh) from a DOS program, for
; tools/hostchecks/dos16_hostcheck.py. Beside it in its C: is child.com. It
; gives back what a .COM does not need, then:
;   - runs CHILD.COM with the tail " one": the child's line reaches the screen,
;     4Dh says errorlevel 42 (once: a second 4Dh says 0), and all the memory the
;     child had is free again ("rc 002A then 0000, memory back"); each EXEC
;     gives back every register but AX as it went in, DS and ES too
;   - runs it again with standard output pointed at OUT.TXT (dup, force-dup,
;     the child inherits handle 1, then put back), and shows OUT.TXT -- this
;     time with both FCB pointers FFFF:FFFF, as MS-DOS 6.22's EDIT.COM passes
;     them, which DOS copies past the segment's end rather than refusing
;   - runs MISSING.COM: CF and error 2
; then ends with 0; a step that fails names itself and ends with 1. First,
; before any of it: the registers DOS's entry kept below its INT frame, in
; MS-DOS's order, and 51h keeping none.
        bits 16
        org 0x100

        mov sp, stack_top
        mov ah, 4Ah                     ; keep 4 KiB: the rest is for the child
        mov bx, 0x100
        int 21h
        mov dx, s_shrink
        jc bad
        call largest
        mov [free0], bx

        cli                             ; no IRQ's push over the frame below SP
        mov bx, 1111h                   ; DOS's entry kept the caller's registers below its INT
        mov cx, 2222h                   ; frame in MS-DOS's order -- AX BX CX DX SI DI BP DS ES --
        mov dx, 3333h                   ; and the PSP's 2Eh points at them
        mov ah, 19h
        int 21h
        les di, [2Eh]
        mov dx, s_frame
        cmp word [es:di + 2], 1111h
        jne bad
        cmp word [es:di + 4], 2222h
        jne bad
        cmp word [es:di + 6], 3333h
        jne bad
        push ax                         ; 51h saves nothing (a TSR calls it inside another call):
        push ax                         ; from 4 bytes deeper, 2Eh would move if it did
        mov ah, 51h
        int 21h
        pop ax
        pop ax
        cmp di, [2Eh]
        jne bad
        sti
        push ds
        pop es

        mov word [tail], tail1
        call run_child
        mov dx, s_exec
        jc bad
        mov ah, 4Dh                     ; the child's end: AH 0 (normal), AL 42
        int 21h
        mov [rc], ax
        mov ah, 4Dh                     ; asked again: DOS answers once
        int 21h
        mov [rc2], ax
        mov dx, s_rc
        call puts
        mov ax, [rc]
        call hex
        mov dx, s_then
        call puts
        mov ax, [rc2]
        call hex
        call largest
        mov dx, s_leak
        cmp bx, [free0]
        jne bad
        mov dx, s_back
        call puts

        mov ah, 3Ch                     ; OUT.TXT, and standard output pointed at it
        xor cx, cx
        mov dx, outname
        int 21h
        mov dx, s_create
        jc bad
        mov [fh], ax
        mov ah, 45h
        mov bx, 1
        int 21h
        mov [saved], ax
        mov ah, 46h
        mov bx, [fh]
        mov cx, 1
        int 21h
        mov word [tail], tail2
        mov byte [nofcb], 1
        call run_child
        mov dx, s_exec
        jc bad
        mov ah, 46h                     ; standard output back
        mov bx, [saved]
        mov cx, 1
        int 21h
        mov ah, 3Eh
        mov bx, [saved]
        int 21h
        mov ah, 3Eh
        mov bx, [fh]
        int 21h
        mov ah, 3Dh                     ; and what the child wrote, shown
        xor al, al
        mov dx, outname
        int 21h
        mov dx, s_open
        jc bad
        mov bx, ax
        mov ah, 3Fh
        mov cx, 64
        mov dx, buf
        int 21h
        mov cx, ax
        push bx
        mov dx, s_file
        call puts
        mov ah, 40h
        mov bx, 1
        mov dx, buf
        int 21h
        pop bx
        mov ah, 3Eh
        int 21h

        mov ax, 4B00h                   ; a program that is not there
        mov dx, missing
        mov bx, pblock
        int 21h
        push cs
        pop ds
        mov dx, s_missing
        jnc bad
        cmp ax, 2
        jne bad
        mov dx, s_ok
        call puts
        mov ax, 4C00h
        int 21h

bad:    call puts
        mov ax, 4C01h
        int 21h

; EXEC CHILD.COM with [tail]: every register but AX comes back as it went in, as MS-DOS's end of
; a child popped the parent's own (Pinball Fantasies reads its DS straight after); CF set on a
; refusal, and "registers lost" if they did not.
run_child:
        mov ax, [tail]
        mov [pblock + 2], ax
        mov [pblock + 4], cs
        mov [pblock + 8], cs
        mov [pblock + 12], cs
        cmp byte [nofcb], 0
        je .fcbs
        mov ax, 0FFFFh
        mov [pblock + 6], ax
        mov [pblock + 8], ax
        mov [pblock + 10], ax
        mov [pblock + 12], ax
.fcbs:  mov ax, 4B00h
        mov dx, child
        mov bx, pblock
        push cs
        pop es
        mov si, 5A17h
        mov di, 0D1E5h
        mov bp, 0B0B5h
        int 21h
        jc .ret
        mov ax, cs
        mov cx, ds
        cmp cx, ax
        jne .lost
        mov cx, es
        cmp cx, ax
        jne .lost
        cmp bx, pblock
        jne .lost
        cmp dx, child
        jne .lost
        cmp si, 5A17h
        jne .lost
        cmp di, 0D1E5h
        jne .lost
        cmp bp, 0B0B5h
        jne .lost
        clc
.ret:   push cs
        pop ds
        push cs
        pop es
        ret
.lost:  push cs
        pop ds
        mov dx, s_regs
        jmp bad

largest:
        mov ah, 48h
        mov bx, 0xFFFF
        int 21h
        ret

; DS:DX a string ending in 0, on the console.
puts:   mov si, dx
.c:     lodsb
        test al, al
        jz .e
        mov dl, al
        mov ah, 02h
        int 21h
        jmp .c
.e:     ret

hex:    mov cx, 4                       ; AX as four hex digits
.d:     rol ax, 4
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .p
        add al, 7
.p:     mov dl, al
        mov ah, 02h
        int 21h
        pop ax
        loop .d
        ret

pblock  dw 0, 0, 0, 0x5C, 0, 0x6C, 0
tail    dw 0
nofcb   db 0
tail1   db 4, " one", 13
tail2   db 4, " two", 13
child   db "CHILD.COM", 0
missing db "MISSING.COM", 0
outname db "OUT.TXT", 0
s_shrink db "shrink failed", 0
s_exec  db "exec failed", 0
s_regs  db "registers lost", 0
s_frame db "registers kept out of DOS's order", 0
s_leak  db "memory leaked", 0
s_create db "create failed", 0
s_open  db "open failed", 0
s_missing db "a missing program ran", 0
s_rc    db "rc ", 0
s_then  db " then ", 0
s_back  db ", memory back", 13, 10, 0
s_file  db "OUT.TXT: ", 0
s_ok    db "EXEC OK", 13, 10, 0
free0   dw 0
rc      dw 0
rc2     dw 0
fh      dw 0
saved   dw 0
buf     times 64 db 0
        times 256 db 0
stack_top:
