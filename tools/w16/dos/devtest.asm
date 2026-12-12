; devtest.sys -- an installable character device driver, DEVTEST$, for tools/hostchecks/dos16_hostcheck.py:
; loaded by CONFIG.SYS's DEVICE= or the shell's DEVLOAD (command16.c, dos16.c's dos16_device_load()).
; Its INIT prints a line through INT 21h, says whether a byte written at C800:0000 reads back (RAM) or
; as FFh (an empty bus, as under the himem manager), keeps the command line DOS handed it (up to its CR) after its
; header, and answers a break address past that copy, so only the header, the entries and the copy stay.
; Any other request is "unknown command". devchain.com finds it in the chain and prints the copy.
        bits 16
        org 0

hdr:    dd -1                           ; the next driver: DOS links it in
        dw 8000h                        ; a character device
        dw strat
        dw intr
        db "DEVTEST$"
args:   times 40 db 0                   ; INIT's command line, NUL-ended (devchain.com reads it at 12h)
req:    dd 0

strat:  mov [cs:req], bx
        mov [cs:req + 2], es
        retf

intr:   push ax
        push bx
        push cx
        push dx
        push si
        push di
        push ds
        push es
        les bx, [cs:req]
        mov word [es:bx + 3], 8103h     ; done, error: unknown command
        cmp byte [es:bx + 2], 0
        jne .out
        push cs
        pop ds
        mov dx, s_init
        mov ah, 9
        int 21h
        mov ax, 0C800h                  ; upper memory, write-tested as EMM386 tests it
        mov ds, ax
        mov byte [0], 0
        mov al, [0]
        push cs
        pop ds
        mov dx, s_ram
        test al, al
        jz .said
        mov dx, s_empty
.said:  mov ah, 9
        int 21h
        les bx, [cs:req]
        push es
        push bx
        lds si, [es:bx + 18]            ; the command line after DEVICE=
        push cs
        pop es
        mov di, args
        mov cx, 39
.copy:  lodsb
        cmp al, 13
        je .end
        stosb
        loop .copy
.end:   mov byte [es:di], 0
        pop bx
        pop es
        mov word [es:bx + 14], init     ; the break: INIT's code goes
        mov [es:bx + 16], cs
        mov word [es:bx + 3], 0100h     ; done
.out:   pop es
        pop ds
        pop di
        pop si
        pop dx
        pop cx
        pop bx
        pop ax
        retf

init:
s_init  db "DEVTEST: INIT", 13, 10, "$"
s_empty db "DEVTEST: upper memory is empty", 13, 10, "$"
s_ram   db "DEVTEST: upper memory holds RAM", 13, 10, "$"
