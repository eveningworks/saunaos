; hello.com -- the first DOS program w16 runs (docs/design/dos-design.md, stage 0):
; a .COM image, loaded at PSP:0100, printing through INT 21h. Built with
; `nasm -f bin`; tools/hostchecks/dos16_hostcheck.py runs it headless and
; reads the screen back.
        bits 16
        org 0x100

start:  mov dx, msg
        mov ah, 09h                     ; a '$'-terminated string
        int 21h
        mov ah, 30h                     ; the DOS version: AL major, AH minor
        int 21h
        add al, '0'
        mov [ver], al
        mov al, ah
        aam                             ; two decimal digits of the minor version
        add ax, '00'
        xchg al, ah
        mov [ver + 2], ax
        mov ah, 40h                     ; write to a handle: 1, standard output
        mov bx, 1
        mov cx, verlen
        mov dx, vermsg
        int 21h
        mov ah, 02h                     ; one character
        mov dl, '!'
        int 21h
        mov ax, 0E0Dh                   ; the BIOS teletype, past DOS: CR, LF
        int 10h
        mov al, 0Ah
        int 10h
        mov ax, 4C00h
        int 21h

msg:    db 'Hello from DOS on SaunaOS!', 13, 10, '$'
vermsg: db 'This is DOS '
ver:    db '?.??'
verlen  equ $ - vermsg
