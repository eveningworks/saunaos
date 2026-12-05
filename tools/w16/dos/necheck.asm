; necheck.exe -- an NE program marked for OS/2, as Borland Pascal's and C++'s
; 16-bit DPMI programs are (Tyrian's SETUP.EXE), for
; tools/hostchecks/dos16_hostcheck.py: w16 must take it for a DOS program and
; run its MZ stub, as DOS does -- the stub of a real one starts RTM -- not hand
; it to the Windows loader. The stub prints "NE STUB OK" and ends with 0. The
; NE header is only its signature and its target OS byte (36h = 1, OS/2).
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
        dd ne - header                          ; the new header

        align 16, db 0
code:   push cs
        pop ds
        mov dx, msg - code
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h
msg     db "NE STUB OK", 13, 10, "$"

        align 16, db 0
ne:     db 'NE'
        times 0x36 - ($ - ne) db 0
        db 1                                    ; target OS: OS/2 -- Windows' say 2
        times 0x40 - ($ - ne) db 0
FILE_SIZE equ $ - header
