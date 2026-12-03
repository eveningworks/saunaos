; child.com -- the program exectest.com and the batch checks start, for
; tools/hostchecks/dos16_hostcheck.py: prints "child:" and its command tail, then
; "env=" and the environment's GREET (empty when unset), through handle 1 --
; so a parent's redirection of standard output carries it -- and ends with
; errorlevel 42.
        bits 16
        org 0x100

        mov dx, s_child
        call puts
        mov si, 0x81                    ; the tail, up to its CR
        xor ch, ch
        mov cl, [0x80]
        mov dx, si
        mov bx, 1
        mov ah, 40h
        int 21h
        mov dx, s_env
        call puts
        mov es, [0x2C]                  ; the environment: strings, each ending in 0, then a 0
        xor di, di
.var:   cmp byte [es:di], 0
        je .none
        mov si, greet
        mov bx, di
.cmp:   lodsb
        test al, al
        jz .found
        cmp al, [es:bx]
        jne .next
        inc bx
        jmp .cmp
.next:  xor al, al                      ; on to the next string
        mov cx, 0xFFFF
        repne scasb
        jmp .var
.found: mov dx, bx                      ; the value, to its 0
        mov di, bx
        xor al, al
        mov cx, 0xFFFF
        repne scasb
        mov cx, di
        sub cx, dx
        dec cx
        push ds
        push es
        pop ds
        mov bx, 1
        mov ah, 40h
        int 21h
        pop ds
.none:  mov dx, s_crlf
        call puts
        mov ax, 4C2Ah
        int 21h

; DS:DX a $-less string ending in 0, through handle 1.
puts:   mov si, dx
        xor cx, cx
.len:   cmp byte [si], 0
        je .go
        inc si
        inc cx
        jmp .len
.go:    mov bx, 1
        mov ah, 40h
        int 21h
        ret

s_child db "child:", 0
s_env   db " env=", 0
s_crlf  db 13, 10, 0
greet   db "GREET=", 0
