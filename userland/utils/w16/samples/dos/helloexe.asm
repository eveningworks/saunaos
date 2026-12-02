;dos: exe
; helloexe.exe -- an MZ program for w16's DOS loader (docs/design/dos-design.md,
; stage 0): a header written out here, two code segments and a data segment
; reached through RELOCATIONS (the segment of `data`, and a far call into
; `code2`), and a stack past the load module that only MINALLOC provides. It
; prints, reads the command tail from its PSP, and ends with errorlevel 7.
; Built with `nasm -f bin`: one section, so every offset a segment's code
; uses is written relative to that segment's first byte (C(), D(), F()).
        bits 16
        org 0

%define C(x) ((x) - code)                       ; an offset in the first code segment
%define F(x) ((x) - code2)                      ; ...in the second
%define D(x) ((x) - data)                       ; ...in the data segment

header: db 'MZ'
        dw FILE_SIZE % 512                      ; bytes in the last page
        dw (FILE_SIZE + 511) / 512              ; pages
        dw NRELOCS
        dw (code - header) / 16                 ; the header's size, in paragraphs
        dw STACK_PARAS                          ; minalloc: the stack lies past the load module
        dw 0xFFFF                               ; maxalloc
        dw STACK_SEG                            ; SS, relative to the load segment
        dw STACK_PARAS * 16                     ; SP
        dw 0                                    ; checksum
        dw C(start)                             ; IP
        dw 0                                    ; CS, relative
        dw reltab - header                      ; the relocation table
        dw 0                                    ; overlay
reltab: dw C(r_data) + 1, 0                     ; mov ax, imm16: the immediate
        dw C(r_far) + 3, 0                      ; call far ptr16:16: the segment word
NRELOCS equ ($ - reltab) / 4

        align 16, db 0
code:
start:
r_data: mov ax, (data - code) / 16              ; the loader adds the load segment
        mov ds, ax
        mov dx, D(msg)
        mov ah, 09h
        int 21h
r_far:  call (code2 - code) / 16 : F(greet)
        ; the command tail, from the PSP ES still points at: its length, then the bytes
        mov cl, [es:0x80]
        xor ch, ch
        jcxz done
        mov ah, 09h
        mov dx, D(tailmsg)
        int 21h
        push ds
        push es
        pop ds
        mov dx, 0x81
        mov bx, 1
        mov ah, 40h
        int 21h
        pop ds
done:   mov ah, 09h
        mov dx, D(crlf)
        int 21h
        mov ax, 4C07h
        int 21h

        align 16, db 0
code2:
greet:  mov ah, 09h                             ; DS is the caller's: the data segment
        mov dx, D(farmsg)
        int 21h
        retf

        align 16, db 0
data:
msg:     db 'Hello from an MZ program!', 13, 10, '$'
farmsg:  db 'A far call through a relocation.', 13, 10, '$'
tailmsg: db 'Tail:$'
crlf:    db 13, 10, '$'
data_end:

FILE_SIZE   equ data_end - header
STACK_SEG   equ (data_end - code + 15) / 16
STACK_PARAS equ 16
