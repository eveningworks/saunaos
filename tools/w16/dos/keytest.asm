; keytest.com -- the keyboard and the console for tools/hostchecks/dos16_hostcheck.py.
; It hooks INT 9 (counting every scan code, then chaining to the BIOS) and
; INT 1Ch (counting timer ticks), reads a line with INT 21h 0Ah and prints it
; back, waits for one key through INT 16h 00h and prints its scan code and
; character in hex, then HLTs until 18 more ticks have come -- a second of
; emulated time, idle. It prints how many scan codes its INT 9 saw and how
; many ticks 40:6C counted against its own, restores both vectors and ends
; with 0. The host check types "hi!\r" then F1 into it.
        bits 16
        org 0x100

        mov ax, 3509h                   ; keep the old INT 9 and INT 1Ch, hook both
        int 21h
        mov [old9], bx
        mov [old9 + 2], es
        mov ax, 351Ch
        int 21h
        mov [old1c], bx
        mov [old1c + 2], es
        mov dx, int9
        mov ax, 2509h
        int 21h
        mov dx, int1c
        mov ax, 251Ch
        int 21h

        mov dx, s_prompt
        mov ah, 09h
        int 21h
        mov dx, line                    ; a line, typed: 0Ah echoes it
        mov ah, 0Ah
        int 21h
        mov dx, s_crlf
        mov ah, 09h
        int 21h
        mov dx, s_got
        mov ah, 09h
        int 21h
        xor bx, bx                      ; what was typed, between brackets
        mov bl, [line + 1]
        mov byte [line + 2 + bx], '$'
        mov dx, line + 2
        mov ah, 09h
        int 21h
        mov dx, s_close
        mov ah, 09h
        int 21h

        xor ah, ah                      ; one key, waited for
        int 16h
        push ax
        mov dx, s_key
        mov ah, 09h
        int 21h
        pop ax
        call hex4
        mov dx, s_crlf
        mov ah, 09h
        int 21h

        push ds                         ; 18 ticks of idle: HLT until our INT 1Ch has counted them
        xor ax, ax
        mov ds, ax
        mov si, [046Ch]
        pop ds
        mov [bda0], si
        mov ax, [ticks]
        add ax, 18
        mov [until], ax
sleep:  sti
        hlt
        mov ax, [ticks]
        cmp ax, [until]
        jb sleep

        mov dx, s_codes                 ; the scan codes INT 9 saw
        mov ah, 09h
        int 21h
        mov ax, [codes]
        call hex4
        mov dx, s_bda                   ; and 40:6C's count over the wait
        mov ah, 09h
        int 21h
        push ds
        xor ax, ax
        mov ds, ax
        mov ax, [046Ch]
        pop ds
        sub ax, [bda0]
        call hex4
        mov dx, s_crlf
        mov ah, 09h
        int 21h

        push ds                         ; the vectors back
        lds dx, [old9]
        mov ax, 2509h
        int 21h
        pop ds
        push ds
        lds dx, [old1c]
        mov ax, 251Ch
        int 21h
        pop ds
        mov ax, 4C00h
        int 21h

; AX as four hex digits.
hex4:   mov cx, 4
.next:  rol ax, 4
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .digit
        add al, 7
.digit: mov dl, al
        mov ah, 02h
        int 21h
        pop ax
        loop .next
        ret

int9:   inc word [cs:codes]             ; count it, then the BIOS turns it into a key
        jmp far [cs:old9]
int1c:  inc word [cs:ticks]
        jmp far [cs:old1c]

s_prompt db "Type: $"
s_got    db "Got [$"
s_close  db "]", 13, 10, "$"
s_key    db "Key $"
s_codes  db "Codes $"
s_bda    db " ticks $"
s_crlf   db 13, 10, "$"
old9     dd 0
old1c    dd 0
codes    dw 0
ticks    dw 0
until    dw 0
bda0     dw 0
line     db 20, 0
         times 21 db 0
