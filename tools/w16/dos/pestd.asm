; pestd.exe -- a 32-bit Windows program with a linker's DOS stub in MSVC's shape, for
; tools/hostchecks/dos16_hostcheck.py: a stub of a few dozen bytes whose MZ header claims 1104
; (three pages, 90h in the last, a 64-byte header) -- past the stub, into the PE header. w16 must
; NOT take it for a DOS program: mz.c measures the stub to the new header, under MZ_REAL_STUB. Its
; message is one the list of linker messages does not know (a localised stub's), so the size
; alone refuses it (pestmsg.asm is the message's case). The PE header is only its signature.
        bits 16
        org 0

header: db 'MZ'
        dw 0x90                                 ; bytes in the last page, as MSVC's
        dw 3                                    ; pages, as MSVC's
        dw 0                                    ; no relocations
        dw 4                                    ; a 64-byte header
        dw 0                                    ; minalloc
        dw 0xFFFF                               ; maxalloc
        dw 0                                    ; SS
        dw 0xB8                                 ; SP
        dw 0                                    ; checksum
        dw 0                                    ; IP
        dw 0                                    ; CS
        dw 0x40                                 ; the relocation table's offset
        dw 0                                    ; overlay
        times 0x3C - ($ - header) db 0
        dd pe - header

code:   push cs
        pop ds
        mov dx, msg - code
        mov ah, 09h
        int 21h
        mov ax, 4C01h
        int 21h
msg     db "Dieses Programm braucht Windows.", 13, 10, "$"

        align 16, db 0
pe:     db 'PE', 0, 0
        times 1200 - ($ - header) db 0          ; the file reaches past the header's claim
