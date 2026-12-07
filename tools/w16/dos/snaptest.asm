; snaptest.com -- a program to take a snapshot in the middle of (userland/utils/w16/dossnap16.c), for
; tools/hostchecks/dos16_hostcheck.py's snapshot section. For 64 BIOS ticks (3.5 s) it keeps state in
; every place a snapshot must carry: each tick it reads a byte of its own file through one handle and
; writes it through another (SNAP.OUT), stores it into an EMS page mapped at the frame (256 bytes
; apart, so its later quarters are still zero mid-run), draws a band of
; that colour in VESA's 640x480x256 through the bank it switches to, turns the PC speaker on or off at a
; pitch from PIT channel 2, and moves a note held on the OPL3 to a pitch from the byte. Then mode 3, SNAP.OUT read back whole, and the sums printed: the bytes
; read, the EMS page's, SNAP.OUT's, as "SNAP rrrr eeee oooo". Ends 0, or 1 naming the step that failed.
        bits 16
        org 0x100

TICKS   equ 64

%macro say 1
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro

start:
        mov word [cur], s_open
        mov ax, 3D00h                   ; this program, to read a byte a tick
        mov dx, myname
        int 21h
        jc bad
        mov [fin], ax
        mov ah, 3Ch                     ; SNAP.OUT, written a byte a tick
        xor cx, cx
        mov dx, outname
        int 21h
        jc bad
        mov [fout], ax

        mov word [cur], s_ems
        mov ah, 41h                     ; EMS: the frame, a page, mapped at its first quarter
        int 67h
        test ah, ah
        jnz bad
        mov [frame], bx
        mov ah, 43h
        mov bx, 1
        int 67h
        test ah, ah
        jnz bad
        mov [handle], dx
        mov ax, 4400h
        xor bx, bx
        int 67h
        test ah, ah
        jnz bad

        mov word [cur], s_vesa
        mov ax, 4F02h                   ; 640x480, 256 colours, banked
        mov bx, 0101h
        int 10h
        cmp ax, 004Fh
        jne bad

        mov si, opl_on                  ; a note on the OPL3's first voice, held to the end
        call opl_list

        mov al, 0B6h                    ; PIT 2: a square wave, its count set each tick
        out 43h, al

        xor ah, ah                      ; the tick count to wait past
        int 1Ah
        mov [last], dx

.tick:  xor ah, ah                      ; the next BIOS tick
        int 1Ah
        cmp dx, [last]
        je .tick
        mov [last], dx

        mov word [cur], s_read
        mov ah, 3Fh                     ; a byte of this program
        mov bx, [fin]
        mov cx, 1
        mov dx, byte_in
        int 21h
        jc bad
        cmp ax, 1
        jne bad
        xor ah, ah
        mov al, [byte_in]
        add [sum_read], ax

        mov word [cur], s_write
        mov ah, 40h                     ; ...into SNAP.OUT
        mov bx, [fout]
        mov cx, 1
        mov dx, byte_in
        int 21h
        jc bad
        cmp ax, 1
        jne bad

        mov es, [frame]                 ; ...into the EMS page, 256 bytes apart: all four of its 4 KiB
        mov di, [n]                     ; quarters written in turn
        shl di, 8
        mov al, [byte_in]
        mov [es:di], al

        mov ax, 4F05h                   ; ...as a band of its colour, in bank n & 3
        xor bx, bx
        mov dx, [n]
        and dx, 3
        int 10h
        mov ax, 0A000h
        mov es, ax
        mov ax, [n]
        shr ax, 2
        mov cx, 640 * 4
        mul cx
        mov di, ax                      ; the band's row within the bank: (n >> 2) * 4 rows
        mov al, [byte_in]
        mov cx, 640 * 4
        cld
        rep stosb

        mov al, [byte_in]               ; the speaker: on at a pitch from the byte on even ticks
        out 42h, al
        mov al, 4
        out 42h, al
        in al, 61h
        and al, 0FCh
        test word [n], 1
        jnz .quiet
        or al, 3
.quiet: out 61h, al

        mov bl, 0A0h                    ; the note's pitch from the byte
        mov bh, [byte_in]
        call opl

        inc word [n]
        cmp word [n], TICKS
        jb .tick

        in al, 61h                      ; the end: quiet, text, the sums
        and al, 0FCh
        out 61h, al
        mov bl, 0B0h                    ; the note off
        mov bh, 11h
        call opl
        mov ax, 3
        int 10h

        mov word [cur], s_sum
        mov es, [frame]                 ; the EMS page's bytes
        xor si, si
        xor bx, bx
        mov cx, TICKS
.ems:   xor ah, ah
        mov al, [es:si]
        add bx, ax
        add si, 256
        loop .ems
        mov [sum_ems], bx
        mov ah, 3Eh
        mov bx, [fout]
        int 21h
        mov ax, 3D00h                   ; SNAP.OUT read back whole
        mov dx, outname
        int 21h
        jc bad
        mov bx, ax
.back:  mov ah, 3Fh
        mov cx, 1
        mov dx, byte_in
        int 21h
        jc bad
        test ax, ax
        jz .eof
        xor ah, ah
        mov al, [byte_in]
        add [sum_out], ax
        jmp .back
.eof:   mov ah, 3Eh
        int 21h
        mov ah, 45h                     ; the EMS page back
        mov dx, [handle]
        int 67h

        mov ax, [sum_read]
        mov di, line + 5
        call hex
        mov ax, [sum_ems]
        mov di, line + 10
        call hex
        mov ax, [sum_out]
        mov di, line + 15
        call hex
        say line
        mov ax, 4C00h
        int 21h

bad:    mov ax, 3                       ; the step, in text
        int 10h
        say failed
        mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; OPL register BL set to BH, through the AdLib's ports.
opl:    mov dx, 388h
        mov al, bl
        out dx, al
        inc dx
        mov al, bh
        out dx, al
        ret

; The register, value pairs at SI, to a 0 register.
opl_list:
        lodsw
        test al, al
        jz .done
        mov bx, ax
        call opl
        jmp opl_list
.done:  ret

; AX as four hex digits at DI.
hex:    mov cx, 4
.d:     rol ax, 4
        mov bl, al
        and bl, 0Fh
        add bl, '0'
        cmp bl, '9'
        jbe .s
        add bl, 7
.s:     mov [di], bl
        inc di
        loop .d
        ret

; Waveform select on, a plain two-operator voice with a long sustain, then the note keyed on.
opl_on  db 01h, 20h, 20h, 01h, 23h, 01h, 40h, 10h, 43h, 00h, 60h, 0F0h, 63h, 0F0h, 80h, 77h, 83h, 77h
        db 0C0h, 0Eh, 0A0h, 98h, 0B0h, 31h, 0, 0
myname  db "SNAPTEST.COM", 0
outname db "SNAP.OUT", 0
line    db "SNAP rrrr eeee oooo", 13, 10, "$"
failed  db "SNAPTEST failed: $"
s_open  db "open", 13, 10, "$"
s_ems   db "EMS", 13, 10, "$"
s_vesa  db "VESA", 13, 10, "$"
s_read  db "read", 13, 10, "$"
s_write db "write", 13, 10, "$"
s_sum   db "sums", 13, 10, "$"
cur     dw s_open
fin     dw 0
fout    dw 0
frame   dw 0
handle  dw 0
last    dw 0
n       dw 0
sum_read dw 0
sum_ems dw 0
sum_out dw 0
byte_in db 0
