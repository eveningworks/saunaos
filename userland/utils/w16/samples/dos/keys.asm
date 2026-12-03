; keys.com -- a DOS program that reads the keyboard (docs/design/dos-design.md,
; stage 1): a line typed through INT 21h 0Ah, then each key through INT 16h
; 00h, its scan code and character in hex, until Esc. Built with
; `nasm -f bin`; tools/hostchecks/dos16_hostcheck.py types into it headless
; and tools/tests/gui/dos16_window_test.py through the window.
        bits 16
        org 0x100

start:  mov dx, s_ask
        mov ah, 09h
        int 21h
        mov dx, name                    ; a line: byte 0 its room, byte 1 the count typed
        mov ah, 0Ah
        int 21h
        xor bx, bx
        mov bl, [name + 1]
        mov byte [name + 2 + bx], '$'
        mov dx, s_hello
        mov ah, 09h
        int 21h
        mov dx, name + 2
        mov ah, 09h
        int 21h
        mov dx, s_keys
        mov ah, 09h
        int 21h

next:   xor ah, ah                      ; a key, waited for: AH its scan code, AL its character
        int 16h
        cmp al, 27
        je done
        push ax
        mov dx, s_key
        mov ah, 09h
        int 21h
        pop ax
        push ax
        call hex4
        pop ax
        cmp al, ' '                     ; a character that prints, after it
        jb .eol
        cmp al, 7Eh
        ja .eol
        push ax
        mov dl, ' '
        mov ah, 02h
        int 21h
        pop ax
        mov dl, al
        mov ah, 02h
        int 21h
.eol:   mov dx, s_crlf
        mov ah, 09h
        int 21h
        jmp next

done:   mov dx, s_bye
        mov ah, 09h
        int 21h
        mov ax, 4C00h
        int 21h

; AX as four hex digits.
hex4:   mov cx, 4
.digit: rol ax, 4
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .put
        add al, 7
.put:   mov dl, al
        mov ah, 02h
        int 21h
        pop ax
        loop .digit
        ret

s_ask    db "What is your name? $"
s_hello  db 13, 10, "Hello, $"
s_keys   db "!", 13, 10, "Press keys; Esc ends.", 13, 10, "$"
s_key    db "Key $"
s_bye    db "Bye.", 13, 10, "$"
s_crlf   db 13, 10, "$"
name     db 30, 0
         times 31 db 0
