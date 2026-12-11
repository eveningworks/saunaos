; tsr27.com -- INT 27h, the old stay-resident call, for
; tools/hostchecks/dos16_hostcheck.py, as MS-DOS 4.0's Stay_resident (PROC.ASM)
; has it: 31h with code 0, DX's bytes from the PSP rounded up to paragraphs.
; It runs itself as a child (the tail " x"), which hooks INT 60h with a
; handler in its first bytes and ends with INT 27h, DX the handler's end. Then:
;   - 4Dh gives 0300h: ended resident, code 0
;   - INT 60h's segment is the child's PSP, its MCB owned by it and as long as
;     DX's bytes rounded UP (11h paragraphs for 106h bytes, not 10h)
;   - INT 60h answers 1234h from the code that stayed
; then "TSR27 OK" and ends with 0; a step that fails names itself and ends
; with 1.
        bits 16
        org 0x100

        jmp short start
h60:    mov ax, 1234h                   ; what stays: PSP:0100 to res_end
        iret
res_end:                                ; 106h: 11h paragraphs rounded up, 10h down

start:  mov sp, stack_top
        cmp byte [0x82], 'x'
        je child

        mov ah, 4Ah                     ; keep 4 KiB: the rest is for the child
        mov bx, 0x100
        int 21h
        mov dx, s_shrink
        jc bad

        mov [pblock + 4], cs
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
        mov dx, s_end
        cmp ax, 0300h
        jne bad

        mov ax, 3560h                   ; ES:BX: the resident handler, at the child's PSP
        int 21h
        mov dx, s_vector
        cmp bx, h60
        jne bad
        mov ax, es
        dec ax
        mov es, ax                      ; its MCB
        mov ax, es
        inc ax
        mov dx, s_owner
        cmp [es:1], ax
        jne bad
        mov dx, s_size
        cmp word [es:3], (res_end - $$ + 0x100 + 15) / 16
        jne bad

        xor ax, ax
        int 60h
        mov dx, s_call
        cmp ax, 1234h
        jne bad

        mov dx, s_ok
        call puts
        mov ax, 4C00h
        int 21h

child:  mov ax, 2560h
        mov dx, h60
        int 21h
        mov dx, res_end                 ; bytes from the PSP, not paragraphs
        int 27h
        mov dx, s_stayed                ; still here: INT 27h returned
        jmp bad

bad:    call puts
        mov ax, 4C01h
        int 21h

puts:   mov si, dx                      ; the 0-ended string at DS:DX, and a new line
.next:  lodsb
        test al, al
        jz .end
        mov dl, al
        mov ah, 02h
        int 21h
        jmp .next
.end:   mov dl, 13
        mov ah, 02h
        int 21h
        mov dl, 10
        mov ah, 02h
        int 21h
        ret

self:   db "TSR27.COM", 0
ctail:  db 2, " x", 13
fcb:    db 0, "           ", 0, 0, 0, 0
pblock: dw 0, ctail, 0, fcb, 0, fcb, 0
s_shrink: db "FAIL: 4Ah", 0
s_exec: db "FAIL: EXEC", 0
s_end:  db "FAIL: the child's end is not resident (4Dh 0300h)", 0
s_vector: db "FAIL: INT 60h is not the child's handler", 0
s_owner: db "FAIL: the resident block's owner", 0
s_size: db "FAIL: the resident block's size is not DX's bytes rounded up", 0
s_call: db "FAIL: the resident handler did not answer", 0
s_stayed: db "FAIL: INT 27h returned", 0
s_ok:   db "TSR27 OK", 0
        align 2
        times 128 dw 0
stack_top:
