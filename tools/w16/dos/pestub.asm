; pestub.exe -- a 32-bit Windows program whose DOS stub is a program of its own, as Comanche's
; Windows 95 update is (its COMANCHE.EXE starts C1.EXE under DOS), for
; tools/hostchecks/dos16_hostcheck.py: w16 must take it for a DOS program and run the stub, as DOS
; does, not hand it to the Windows side. The stub prints "PE STUB OK" and ends with 0; its load
; module is padded to a real program's size (mz.c's MZ_REAL_STUB). The PE header is only its
; signature. pestd.asm is the other side: a linker's stub, which stays refused.
        bits 16
        org 0

header: db 'MZ'
        dw FILE_SIZE % 512                      ; bytes in the last page
        dw (FILE_SIZE + 511) / 512              ; pages
        dw 0                                    ; no relocations
        dw (code - header) / 16                 ; the header's size, in paragraphs
        dw 16                                   ; minalloc: a stack past the module
        dw 0xFFFF                               ; maxalloc
        dw (FILE_SIZE - (code - header) + 15) / 16   ; SS, relative: just past the module
        dw 256                                  ; SP
        dw 0                                    ; checksum
        dw 0                                    ; IP
        dw 0                                    ; CS, relative
        dw 0x40                                 ; the relocation table's offset: 40h, a new-format file
        dw 0                                    ; overlay
        times 0x3C - ($ - header) db 0
        dd pe - header                          ; the new header

        align 16, db 0
code:   push cs
        pop ds
        mov dx, msg - code
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h
msg     db "PE STUB OK", 13, 10, "$"
        times 600 db 0                          ; a real stub's size

        align 16, db 0
pe:     db 'PE', 0, 0
        times 0xF8 - ($ - pe) db 0
FILE_SIZE equ $ - header
