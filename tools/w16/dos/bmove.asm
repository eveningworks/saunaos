; bmove.com -- INT 15h 87h, the AT BIOS's block move (bios16.c's block_move()), for
; tools/hostchecks/dos16_hostcheck.py: 32 bytes moved by it into an XMS block locked for its address,
; read back through XMS's own move (0Bh) -- another path to the same bytes -- and a move whose
; destination lies past the machine's memory refused with AH 02h and CF. Prints "BMOVE OK" and ends 0,
; or names the step that failed and ends 1.
        bits 16
        cpu 386
        org 100h

        mov ax, 4300h                   ; XMS: its entry, a 1 KiB block, locked for its address
        int 2Fh
        cmp al, 80h
        jne bad
        mov ax, 4310h
        int 2Fh
        mov [xms], bx
        mov [xms + 2], es
        mov ah, 09h
        mov dx, 1
        call far [xms]
        test ax, ax
        jz bad
        mov [handle], dx
        mov ah, 0Ch
        call far [xms]
        test ax, ax
        jz bad
        mov [dst_lin], bx
        mov [dst_lin + 2], dx

        xor eax, eax                    ; the move: source here, destination the block
        mov ax, cs
        shl eax, 4
        add eax, pattern
        mov [gdt + 12h], ax
        shr eax, 16
        mov [gdt + 14h], al
        mov [gdt + 17h], ah
        mov eax, [dst_lin]
        mov [gdt + 1Ah], ax
        shr eax, 16
        mov [gdt + 1Ch], al
        mov [gdt + 1Fh], ah
        push cs
        pop es
        mov si, gdt
        mov cx, 16                      ; words
        mov ah, 87h
        int 15h
        jc bad
        test ah, ah
        jnz bad

        mov ax, [handle]                ; read back by XMS's move into `back`
        mov [xmove + 4], ax
        mov [xmove + 0Eh], cs
        mov si, xmove
        mov ah, 0Bh
        call far [xms]
        test ax, ax
        jz bad
        mov si, pattern
        mov di, back
        mov cx, 32
        repe cmpsb
        jne bad

        mov byte [gdt + 1Fh], 0F0h      ; a destination at F0xxxxxxh: past memory
        mov si, gdt
        mov cx, 16
        mov ah, 87h
        int 15h
        jnc bad
        cmp ah, 02h
        jne bad

        mov ah, 0Dh                     ; unlocked and freed
        mov dx, [handle]
        call far [xms]
        mov ah, 0Ah
        mov dx, [handle]
        call far [xms]
        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h
bad:    mov dx, s_bad
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

xms     dd 0
handle  dw 0
dst_lin dd 0
gdt     times 30h db 0                  ; dummy, GDT, source (10h), destination (18h), BIOS CS, SS
        db 0
xmove   dd 32                           ; XMS 0Bh: length, source handle and offset, destination
        dw 0                            ; (handle 0: DX:offset here)
        dd 0
        dw 0
        dw back, 0
pattern db "The AT BIOS moved these 32 bytes"
back    times 32 db 0
s_ok    db "BMOVE OK", 13, 10, "$"
s_bad   db "BMOVE FAILED", 13, 10, "$"
