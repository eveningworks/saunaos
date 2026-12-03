; memtest.com -- DOS memory and vector calls for tools/hostchecks/dos16_hostcheck.py:
; a .COM shrinks the block DOS gave it, an oversized ask fails with CF and the
; largest block in BX, a block is allocated, written and freed, and a vector
; is set, read back and called; the list of lists (52h) lies above IO.SYS's
; 0070h and below the first MCB it names, as MEM sizes DOS by. Prints "MEM OK" and ends with 0, or names
; the step that failed and ends with 1.
        bits 16
        org 0x100

        mov ah, 4Ah                     ; shrink to 64 KiB
        mov bx, 1000h
        int 21h
        mov dx, s_shrink
        jc bad
        mov ah, 48h                     ; more than there is: CF, AX=8, BX = the largest
        mov bx, 0FFFFh
        int 21h
        mov dx, s_toomuch
        jnc bad
        cmp ax, 8
        jne bad
        cmp bx, 8000h                   ; most of 640 KiB is free past our 64
        jb bad
        mov ah, 48h
        mov bx, 100h
        int 21h
        mov dx, s_alloc
        jc bad
        mov es, ax
        mov word [es:0], 1234h
        mov ah, 49h                     ; free it again (ES)
        int 21h
        mov dx, s_free
        jc bad
        mov ax, 2560h                   ; INT 60h -> handler
        mov dx, handler
        int 21h
        mov ax, 3560h
        int 21h
        mov dx, s_vector
        cmp bx, handler
        jne bad
        mov ax, es
        mov cx, cs
        cmp ax, cx
        jne bad
        xor cx, cx
        int 60h
        mov dx, s_call
        cmp cx, 4242h
        jne bad
        mov ah, 52h                     ; ES:BX the list of lists, the first MCB at [ES:BX-2]
        int 21h
        mov dx, s_lol
        mov ax, es
        cmp ax, 70h
        jbe bad
        cmp ax, [es:bx-2]
        jae bad
        mov dx, s_ok
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h

bad:    mov ah, 09h                     ; DX names the step
        int 21h
        mov ax, 4C01h
        int 21h

handler: mov cx, 4242h
        iret

s_ok:      db 'MEM OK$'
s_shrink:  db 'FAIL shrink$'
s_toomuch: db 'FAIL oversized ask$'
s_alloc:   db 'FAIL alloc$'
s_free:    db 'FAIL free$'
s_vector:  db 'FAIL vector$'
s_call:    db 'FAIL call$'
s_lol:     db 'FAIL list of lists$'
