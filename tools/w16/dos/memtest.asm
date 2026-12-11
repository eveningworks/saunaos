; memtest.com -- DOS memory and vector calls for tools/hostchecks/dos16_hostcheck.py:
; a .COM shrinks the block DOS gave it, an oversized ask fails with CF and the
; largest block in BX, a block is allocated, written and freed, and a vector
; is set, read back and called; the list of lists (52h) lies above IO.SYS's
; 0070h and below the first MCB it names, as MEM sizes DOS by; 58h's strategies
; (MS-DOS 4.0's ALLOC.ASM) with free holes of 100h and 40h paragraphs: first fit
; takes the first hole, best fit the smaller, last fit the top of the last free
; block, split high so its MCB keeps the chain's 'Z'; 5800h reads back what
; 5801h set. Prints "MEM OK" and ends with 0, or names the step that failed and
; ends with 1.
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
        mov bx, 100h                    ; two holes, 100h and 40h, each with a block after it
        call alloc
        mov [hole1], ax
        mov bx, 10h
        call alloc
        mov bx, 40h
        call alloc
        mov [hole2], ax
        mov bx, 10h
        call alloc
        mov [sep2], ax
        mov es, [hole1]
        mov ah, 49h
        int 21h
        mov es, [hole2]
        mov ah, 49h
        int 21h
        mov bl, 0                       ; first fit: the first hole
        call strategy
        mov dx, s_first
        cmp ax, [hole1]
        jne bad
        mov bl, 1                       ; best fit: the smaller hole
        call strategy
        mov dx, s_best
        cmp ax, [hole2]
        jne bad
        mov bl, 2                       ; last fit: the top of the last block, its MCB the 'Z'
        call strategy
        mov dx, s_last
        cmp ax, [sep2]
        jbe bad
        dec ax
        mov es, ax
        cmp byte [es:0], 'Z'
        jne bad
        cmp word [es:3], 30h
        jne bad
        mov ax, 5800h                   ; 5800h: what 5801h set
        int 21h
        mov dx, s_get
        cmp ax, 2
        jne bad
        mov ax, 5801h
        xor bx, bx
        int 21h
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

alloc:  mov ah, 48h                     ; BX paragraphs: AX the block, or the step fails
        int 21h
        mov dx, s_alloc
        jc bad
        ret

strategy:                               ; BL the strategy: AX the block 30h paragraphs take, freed again
        mov ax, 5801h
        xor bh, bh
        int 21h
        mov bx, 30h
        call alloc
        push ax
        mov es, ax
        mov ah, 49h
        int 21h
        pop ax
        ret

hole1:  dw 0
hole2:  dw 0
sep2:   dw 0

s_ok:      db 'MEM OK$'
s_shrink:  db 'FAIL shrink$'
s_toomuch: db 'FAIL oversized ask$'
s_alloc:   db 'FAIL alloc$'
s_free:    db 'FAIL free$'
s_vector:  db 'FAIL vector$'
s_call:    db 'FAIL call$'
s_lol:     db 'FAIL list of lists$'
s_first:   db 'FAIL first fit$'
s_best:    db 'FAIL best fit$'
s_last:    db 'FAIL last fit$'
s_get:     db 'FAIL 5800h$'
