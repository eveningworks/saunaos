; loadhi.com -- an MZ program whose header asks for no more memory than its image (maxalloc 0), for
; tools/w16/dos/dosint.asm: DOS loads such a program at the TOP of the largest block (MS-DOS 4.0's
; EXEC.ASM, exec_load_high), the paragraphs between its PSP and its image left free -- KRNL386.EXE gives
; them to the DPMI host. Ends with 42 when its code lies far above its PSP, 7 when just past it.
        bits 16
        org 0

hdr:    db "MZ"
        dw (end - hdr) % 512                    ; bytes in the last page
        dw (end - hdr + 511) / 512              ; pages
        dw 0                                    ; relocations
        dw (code - hdr) / 16                    ; header paragraphs
        dw 0                                    ; minalloc
        dw 0                                    ; maxalloc: load high
        dw 0                                    ; SS, from the load segment
        dw end - code                           ; SP
        dw 0                                    ; checksum
        dw 0                                    ; IP
        dw 0                                    ; CS
        dw 1Ch                                  ; the relocation table
        dw 0                                    ; overlay
        times 32 - ($ - hdr) db 0

code:   mov ax, cs
        mov bx, ds                              ; the PSP
        sub ax, bx
        cmp ax, 1000h                           ; 64 KiB and more above it: the block's top
        mov ax, 4C2Ah
        ja .done
        mov al, 7
.done:  int 21h
        times 64 db 0                           ; the stack
end:
