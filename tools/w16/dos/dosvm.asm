; dosvm.com -- what a DOS virtual machine under Windows 3.11's enhanced mode needs of DOS (dos16.c), for
; tools/hostchecks/dos16_hostcheck.py. The swappable data area 5D06h hands out holds the current PSP
; at 10h, the DTA at 0Ch and the current drive at 16h, as 62h, 2Fh and 19h answer them; and each one
; written there -- as WIN386's DOSMGR swaps in another VM's copy -- is what those calls answer next,
; until the original is written back (D: is the folder DDRIVE beside it). COMSPEC's Z:\COMMAND.COM, which no folder holds, opens to be
; read (as WINOLDAP reads it before a DOS prompt): the shell stub's first bytes, a size by seeking to
; its end, a file on Z: not written to IOCTL, and no writing to it -- nor opening it to write.
; Prints "DOSVM OK" and ends with 0, or names the step that failed and ends with 1.
        bits 16
        cpu 386
        org 0x100

        mov ah, 62h
        int 21h
        mov [psp], bx
        mov ax, 5D06h                   ; the SDA
        push ds
        int 21h
        mov ax, ds
        pop ds
        mov [sda], si
        mov [sda + 2], ax

        mov dx, s_holds                 ; it holds what the calls answer
        les di, [sda]
        mov ax, [psp]
        cmp es:[di + 10h], ax
        jne bad
        cmp word es:[di + 0Ch], 80h     ; the DTA: the PSP's tail
        jne bad
        cmp es:[di + 0Eh], ax
        jne bad
        mov ah, 19h
        int 21h
        mov [drive], al
        les di, [sda]
        cmp es:[di + 16h], al
        jne bad
        mov ah, 1Ah                     ; a DTA set by 1Ah is there too
        mov dx, dta
        int 21h
        les di, [sda]
        cmp word es:[di + 0Ch], dta
        jne bad
        mov ax, cs
        cmp es:[di + 0Eh], ax
        jne bad

        mov dx, s_psp                   ; another VM's PSP swapped in, then ours back
        les di, [sda]
        mov word es:[di + 10h], 1234h
        mov ah, 62h
        int 21h
        les di, [sda]
        mov ax, [psp]
        mov es:[di + 10h], ax
        cmp bx, 1234h
        jne bad
        mov ah, 62h
        int 21h
        cmp bx, [psp]
        jne bad

        mov dx, s_dta                   ; its DTA
        les di, [sda]
        mov word es:[di + 0Ch], 9ABCh
        mov word es:[di + 0Eh], 5678h
        mov ah, 2Fh
        int 21h
        cmp bx, 9ABCh
        jne bad
        mov ax, es
        cmp ax, 5678h
        jne bad

        mov dx, s_drive                 ; its drive: D:
        les di, [sda]
        mov byte es:[di + 16h], 3
        mov ah, 19h
        int 21h
        cmp al, 3
        jne bad
        les di, [sda]
        mov al, [drive]
        mov es:[di + 16h], al
        mov ah, 19h
        int 21h
        cmp al, [drive]
        jne bad

        mov dx, s_shell                 ; Z:\COMMAND.COM, read
        mov ax, 3D00h
        mov dx, comspec
        int 21h
        mov dx, s_shell
        jc bad
        mov [handle], ax
        mov bx, ax
        mov ah, 3Fh
        mov cx, 4
        mov dx, buf
        int 21h
        mov dx, s_shell
        jc bad
        cmp ax, 4
        jne bad
        cmp word [buf], 0C4C4h          ; the stub's first BOP
        jne bad
        mov ax, 4202h                   ; its end: a size
        mov bx, [handle]
        xor cx, cx
        xor dx, dx
        int 21h
        jc bad_shell
        test dx, dx
        jnz bad_shell
        cmp ax, 10h
        jb bad_shell
        mov ax, 4400h                   ; a file on Z:
        mov bx, [handle]
        int 21h
        jc bad_shell
        cmp dx, 59h                     ; Z:, not written
        jne bad_shell
        mov dx, s_write                 ; not written
        mov ah, 40h
        mov bx, [handle]
        mov cx, 1
        mov dx, buf
        int 21h
        mov dx, s_write
        jnc bad
        cmp ax, 5
        jne bad
        mov ah, 3Eh
        mov bx, [handle]
        int 21h
        mov ax, 3D01h                   ; nor opened to be
        mov dx, comspec
        int 21h
        mov dx, s_write
        jnc bad

        mov ah, 9
        mov dx, s_ok
        int 21h
        mov ax, 4C00h
        int 21h

bad_shell:
        mov dx, s_shell
bad:    mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

psp     dw 0
drive   db 0
sda     dd 0
handle  dw 0
buf     times 8 db 0
dta     times 128 db 0
comspec db 'Z:\COMMAND.COM', 0
s_ok    db 'DOSVM OK', 13, 10, '$'
s_holds db 'the SDA does not hold the PSP, DTA and drive', 13, 10, '$'
s_psp   db 'a PSP written into the SDA was not taken', 13, 10, '$'
s_dta   db 'a DTA written into the SDA was not taken', 13, 10, '$'
s_drive db 'a drive written into the SDA was not taken', 13, 10, '$'
s_shell db 'Z:\COMMAND.COM does not read as the shell', 13, 10, '$'
s_write db 'Z:\COMMAND.COM was written', 13, 10, '$'
