; crit.com -- INT 24h, the critical error, for tools/hostchecks/dos16_hostcheck.py,
; as MS-DOS 4.0's HardErr raised and judged it (CTRLC.ASM). Run with D: a
; CD-ROM drive with no disc in it:
;   - its own handler: opening D:\X.TXT raises INT 24h with AH 1Ch (a read in
;     the directory, Retry and Fail allowed), AL 03h (D:), DI 0002h (not
;     ready), and SP at the caller's saved registers -- AX first, 3D00h; the
;     reply Retry runs the open again (a second INT 24h), Fail ends it with CF
;     and 05h, as DOS's error table maps a failed open, and 59h says 83
;   - Ignore, which a directory's read does not allow, answers as Fail; a
;     find (4Eh) failed answers 12h
;   - itself as a child (the tail " y") whose handler answers Abort: DOS ends
;     it, and 4Dh gives the parent 0200h
; then "CRIT OK" and ends with 0, or names the step that failed and ends
; with 1. With the tail " x" it hooks nothing: the open asks COMMAND.COM's
; question on the console, then prints "failed" and the error in hex.
        bits 16
        org 0x100

        mov sp, stack_top
        cmp byte [0x82], 'x'
        je plain
        cmp byte [0x82], 'y'
        je abort_child
        mov ah, 4Ah                     ; keep 4 KiB: the rest is for the child
        mov bx, 0x100
        int 21h

        mov ax, 2524h                   ; Retry, then Fail
        mov dx, handler
        int 21h
        mov byte [replies], 1
        mov byte [replies + 1], 3
        mov ax, 3D00h
        mov dx, xname
        int 21h
        mov dx, s_open
        jnc bad
        cmp ax, 5
        jne bad
        cmp byte [calls], 2
        jne bad
        cmp word [seen_ax], 1C03h
        jne bad
        cmp word [seen_di], 2
        jne bad
        cmp word [seen_saved], 3D00h
        jne bad
        mov ah, 59h                     ; the extended error: 83, fail on INT 24h
        xor bx, bx
        int 21h
        mov dx, s_ext
        cmp ax, 83
        jne bad

        mov byte [calls], 0             ; Ignore, not allowed: as Fail
        mov byte [replies], 0
        mov ax, 3D00h
        mov dx, xname
        int 21h
        mov dx, s_ignore
        jnc bad
        cmp ax, 5
        jne bad
        cmp byte [calls], 1
        jne bad

        mov byte [calls], 0             ; a find, failed: 12h
        mov byte [replies], 3
        mov ah, 4Eh
        xor cx, cx
        mov dx, xall
        int 21h
        mov dx, s_find
        jnc bad
        cmp ax, 12h
        jne bad

        mov [pblock + 4], cs            ; Abort in a child: its end a critical error's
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
        mov dx, s_abort
        cmp ax, 0200h
        jne bad
        mov dx, s_ok
        call puts
        mov ax, 4C00h
        int 21h

abort_child:
        mov byte [replies], 2
        mov byte [replies + 1], 2
        mov ax, 2524h
        mov dx, handler
        int 21h
        mov ax, 3D00h
        mov dx, xname
        int 21h
        mov dx, s_went_on
        jmp bad

plain:  mov ax, 3D00h                   ; COMMAND.COM's question; "failed" and the error after Fail
        mov dx, xname
        int 21h
        push ax
        mov dx, s_failed
        mov ah, 09h
        int 21h
        pop ax
        call hex4
        mov dx, crlf
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h

handler:                                ; the reply for this call (replies[calls]), and what DOS gave
        push bp
        mov bp, sp
        push bx
        mov [cs:seen_ax], ax
        mov [cs:seen_di], di
        mov bx, [bp + 8]                ; past BP and the INT's IP CS F: the caller's saved AX
        mov [cs:seen_saved], bx
        xor bx, bx
        mov bl, [cs:calls]
        mov al, [cs:replies + bx]
        inc byte [cs:calls]
        pop bx
        pop bp
        iret

bad:    call puts
        mov ax, 4C01h
        int 21h

puts:   mov ah, 09h                     ; the $-ended string at DS:DX, and a new line
        int 21h
        mov dx, crlf
        mov ah, 09h
        int 21h
        ret

hex4:   mov cx, 4                       ; AX in four hex digits
.dig:   rol ax, 4
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .out
        add al, 7
.out:   mov dl, al
        mov ah, 02h
        int 21h
        pop ax
        loop .dig
        ret

calls:  db 0
replies: db 0, 0, 0, 0
seen_ax: dw 0
seen_di: dw 0
seen_saved: dw 0
xname:  db "D:\X.TXT", 0
xall:   db "D:\*.*", 0
self:   db "CRIT.COM", 0
ctail:  db 2, " y", 13
pblock: dw 0, ctail, 0, 5Ch, 0, 6Ch, 0
crlf:   db 13, 10, "$"
s_open: db "FAIL: open (Retry, Fail)$"
s_ext:  db "FAIL: 59h$"
s_ignore: db "FAIL: Ignore$"
s_find: db "FAIL: find$"
s_exec: db "FAIL: EXEC$"
s_abort: db "FAIL: the child's end is not a critical error's$"
s_went_on: db "FAIL: Abort went on$"
s_failed: db "failed $"
s_ok:   db "CRIT OK$"

        align 2
        times 256 db 0
stack_top:
