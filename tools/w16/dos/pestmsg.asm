; pestmsg.exe -- a 32-bit Windows program whose DOS stub prints a linker's "This program cannot be
; run in DOS mode.", for tools/hostchecks/dos16_hostcheck.py: w16 must NOT take it for a DOS
; program, so a Windows 95 program in a game's folder is never a DOS program that only prints that
; line. Its stub is padded past mz.c's MZ_REAL_STUB, so the message alone refuses it (pestd.asm is
; the size's case). The PE header is only its signature.
        bits 16
        org 0

header: db 'MZ'
        dw FILE_SIZE % 512                      ; bytes in the last page
        dw (FILE_SIZE + 511) / 512              ; pages
        dw 0                                    ; no relocations
        dw (code - header) / 16                 ; the header's size, in paragraphs
        dw 16                                   ; minalloc
        dw 0xFFFF                               ; maxalloc
        dw (FILE_SIZE - (code - header) + 15) / 16   ; SS, relative
        dw 256                                  ; SP
        dw 0                                    ; checksum
        dw 0                                    ; IP
        dw 0                                    ; CS, relative
        dw 0x40                                 ; the relocation table's offset
        dw 0                                    ; overlay
        times 0x3C - ($ - header) db 0
        dd pe - header

        align 16, db 0
code:   push cs
        pop ds
        mov dx, msg - code
        mov ah, 09h
        int 21h
        mov ax, 4C01h
        int 21h
msg     db "This program cannot be run in DOS mode.", 13, 13, 10, "$"
        times 600 db 0

        align 16, db 0
pe:     db 'PE', 0, 0
        times 0xF8 - ($ - pe) db 0
FILE_SIZE equ $ - header
