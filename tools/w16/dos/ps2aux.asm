; ps2aux.com -- the PS/2 mouse at the 8042's auxiliary port (pc16.c, mouse16.c) and the BIOS's word that
; there is one, for tools/hostchecks/dos16_hostcheck.py, with the mouse moved on a timeline of host input
; (its ARGS): INT 11h's equipment word has bit 2 (a pointing device) and INT 15h C0h's table names an
; AT, as Windows 3.1's MOUSE.DRV asks before it looks for a PS/2 mouse; through D4h the mouse answers
; FFh's reset with FAh AAh 00h, F2h with its ID 00h, E8h 03h, and E9h's status with that resolution and
; 100 a second -- each byte in port 60h with 64h's bit 5; then, F4h sent and its own IRQ 12 handler on
; 74h reading 64h and 60h, it hears the moves as packets (10 right and 5 up: 08h 0Ah 05h; the left
; button: 09h 00h 00h), none while A7h has the auxiliary port off, and the move made meanwhile once A8h
; turns it back on (3 right and 3 down: 29h 03h FDh). Prints "PS2 OK" and ends with 0, or names the
; step that failed and ends with 1.
        bits 16
        cpu 386
        org 0x100

        mov dx, s_equip                 ; INT 11h: a pointing device
        int 11h
        test al, 4
        jz bad

        mov dx, s_config                ; INT 15h C0h: ES:BX its table, 8 bytes long, an AT
        push es
        stc
        mov ah, 0C0h
        int 15h
        jc bad
        test ah, ah
        jnz bad
        cmp word [es:bx], 8
        jne bad
        cmp byte [es:bx+2], 0FCh
        jne bad
        pop es

        cli                             ; the replies polled: the BIOS's IRQ 12 must not take them
        mov dx, s_reset                 ; FFh: acknowledged, its self-test passed, its ID
        mov al, 0FFh
        call send
        mov si, r_reset
        mov cx, 3
        call expect

        mov dx, s_id                    ; F2h: a standard mouse
        mov al, 0F2h
        call send
        mov si, r_id
        mov cx, 2
        call expect

        mov dx, s_status                ; E8h 03h, then E9h: off, 1:1, no buttons; resolution 3; 100 a second
        mov al, 0E8h
        call send
        mov si, r_ack
        mov cx, 1
        call expect
        mov al, 03h
        call send
        mov si, r_ack
        mov cx, 1
        call expect
        mov al, 0E9h
        call send
        mov si, r_status
        mov cx, 4
        call expect

        xor ax, ax                      ; its own IRQ 12 handler
        mov es, ax
        mov ax, [es:74h*4]
        mov [old74], ax
        mov ax, [es:74h*4+2]
        mov [old74+2], ax
        mov word [es:74h*4], irq12
        mov [es:74h*4+2], cs

        mov dx, s_enable                ; F4h: reporting on, acknowledged
        mov al, 0F4h
        call send
        mov si, r_ack
        mov cx, 1
        call expect
        sti

        mov dx, s_move                  ; 300 ms: 10 right, 5 up
        mov cx, 3
        call gather
        mov dx, s_button                ; 500 ms: the left button down
        mov cx, 6
        call gather

        mov dx, s_off                   ; A7h: the move at 900 ms waits in the mouse
        mov al, 0A7h
        out 64h, al
        mov bx, 20                      ; ~1.1 s: past it
        call ticks
        cmp word [cnt], 6
        jne bad
        in al, 64h
        test al, 1
        jnz bad
        mov al, 0A8h                    ; A8h: and now it comes
        out 64h, al
        mov dx, s_on
        mov cx, 9
        call gather

        push ds                         ; the three packets, as the mouse made them
        pop es
        mov si, r_packets
        mov di, buf
        mov cx, 9
        mov dx, s_bytes
        repe cmpsb
        jne bad

        cli
        mov dx, s_disable               ; F5h: off again
        mov al, 0F5h
        call send
        mov si, r_ack
        mov cx, 1
        call expect
        xor ax, ax
        mov es, ax
        mov ax, [old74]
        mov [es:74h*4], ax
        mov ax, [old74+2]
        mov [es:74h*4+2], ax
        sti

        mov dx, s_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

bad:    mov ah, 9                       ; DX names the step
        int 21h
        mov ax, 4C01h
        int 21h

; AL to the mouse: D4h at 64h, the byte at 60h.
send:   mov ah, al
        mov al, 0D4h
        out 64h, al
        mov al, ah
        out 60h, al
        ret

; CX bytes from the mouse, polled, each with 64h's bit 5, compared with [SI]; a wrong one fails as DX.
expect: push cx
        xor cx, cx
.wait:  in al, 64h
        test al, 1
        jnz .got
        loop .wait
        jmp bad
.got:   test al, 20h
        jz bad
        in al, 60h
        cmp al, [si]
        jne bad
        inc si
        pop cx
        loop expect
        ret

; Until IRQ 12's handler holds CX bytes, at most ~2 s; fails as DX.
gather: push es
        xor ax, ax
        mov es, ax
        mov bx, [es:46Ch]
        add bx, 36
.wait:  cmp [cnt], cx
        jae .done
        hlt
        mov ax, [es:46Ch]
        cmp ax, bx
        jb .wait
        pop es
        jmp bad
.done:  pop es
        ret

; BX timer ticks, idle.
ticks:  push es
        xor ax, ax
        mov es, ax
        add bx, [es:46Ch]
.wait:  hlt
        cmp [es:46Ch], bx
        jb .wait
        pop es
        ret

; IRQ 12: a byte from the mouse into buf, as a driver that owns the port reads it.
irq12:  push ax
        push bx
        push ds
        push cs
        pop ds
        in al, 64h
        and al, 21h
        cmp al, 21h
        jne .eoi
        in al, 60h
        mov bx, [cnt]
        cmp bx, 16
        jae .eoi
        mov [buf+bx], al
        inc word [cnt]
.eoi:   mov al, 20h
        out 0A0h, al
        out 20h, al
        pop ds
        pop bx
        pop ax
        iret

old74     dd 0
cnt       dw 0
buf       times 16 db 0
r_reset   db 0FAh, 0AAh, 00h
r_id      db 0FAh, 00h
r_ack     db 0FAh
r_status  db 0FAh, 00h, 03h, 100
r_packets db 08h, 0Ah, 05h, 09h, 00h, 00h, 29h, 03h, 0FDh
s_ok      db "PS2 OK$"
s_equip   db "FAIL INT 11h's pointing device$"
s_config  db "FAIL INT 15h C0h's table$"
s_reset   db "FAIL the mouse's reset$"
s_id      db "FAIL the mouse's ID$"
s_status  db "FAIL the mouse's resolution and status$"
s_enable  db "FAIL the mouse's enable$"
s_move    db "FAIL a packet for a move$"
s_button  db "FAIL a packet for a button$"
s_off     db "FAIL A7h's port off$"
s_on      db "FAIL the move held while A7h had the port off$"
s_bytes   db "FAIL the packets' bytes$"
s_disable db "FAIL the mouse's disable$"
