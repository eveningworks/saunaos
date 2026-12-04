; mousetest.com -- the mouse driver for tools/hostchecks/dos16_hostcheck.py
; (mouse16.c), as a program drives it. The host check gives the mouse its
; input on a timeline (dos16_check run --mouse):
;
;     100 at 540 300 720 400    the picture's (540,300): position (480,150)
;     130 btn 1, 160 btn 0      a left click there
;     300 move 10 -5            locked motion: 10 and -5 mickeys
;     330 btn 2                 the right button down
;     360 move -4 3             back, and down
;     390 btn 0                 the right button up
;     450 at 360 200 720 400    the middle, with x's range 100-299: position 200
;
; It installs an INT 33h handler (0Ch, every event), waits with HLT for the
; click and checks what the handler, 03h, 05h and 0Bh say; then the PS/2
; BIOS's INT 15h C2h with a handler of its own, which must hear four packets
; with their sign and button bits; then a range (07h) the picture must span;
; then a position set (04h) inside a range, left shown for the host check to
; find the cursor's cell inverted. It prints "MOUSE OK" and ends with 0, or
; names the check that failed and ends with 1.
;
; With the tail G it instead sets mode 13h, fills it with colour 1, shows the
; cursor at pixel (100,50) and ends: the host check reads the arrow's pixels.
; With H it shows the hardware text cursor (0Ah type 1, CGA's lines 6-7) at
; cell (6,25) and ends: the host check reads where the cursor is, and its lines.
; With W it drives the WheelAPI and double speed on WHEEL_SCRIPT's timeline:
;
;     200 wheel 2               two notches toward the user: the handler's BH
;     400 wheel -3              three away, waiting for 03h's BH
;     520 wheel 5               five more, for 05h with BX FFFFh
;     600 move 40 0             faster than the default 64 mickeys a second:
;                               the cursor moves 80, the mickeys say 40
;     800 move 40 0             under a threshold of 7FFFh: it moves 40
        bits 16
        org 0x100

        cmp byte [0x80], 0
        je text
        cmp byte [0x82], 'G'
        je graphics
        cmp byte [0x82], 'H'
        je hwcursor
        cmp byte [0x82], 'W'
        je wheel

text:   xor ax, ax                      ; reset: installed, two buttons
        int 33h
        mov bp, s_reset
        cmp ax, 0FFFFh
        jne bad
        cmp bx, 2
        jne bad
        mov ax, 24h                     ; the version
        int 33h
        mov bp, s_version
        cmp bx, 0805h
        jne bad

        push cs
        pop es
        mov dx, handler
        mov cx, 7Fh                     ; every condition
        mov ax, 0Ch
        int 33h
        mov ax, 1                       ; shown
        int 33h

wait1:  hlt                             ; until the handler hears the left button go up
        test byte [seen], 4
        jz wait1
        mov bp, s_handler
        cmp byte [seen], 7              ; moved, pressed, released
        jne bad
        cmp word [hx], 480
        jne bad
        cmp word [hy], 144              ; 150 in 8-line rows: a text cell's top
        jne bad
        cmp word [hb], 0
        jne bad

        mov ax, 3                       ; 03h agrees
        int 33h
        mov bp, s_pos
        cmp bx, 0
        jne bad
        cmp cx, 480
        jne bad
        cmp dx, 144
        jne bad
        mov ax, 5                       ; 05h: one left press, where it was; then none
        xor bx, bx
        int 33h
        mov bp, s_press
        cmp bx, 1
        jne bad
        cmp cx, 480
        jne bad
        mov ax, 5
        xor bx, bx
        int 33h
        mov bp, s_press
        cmp bx, 0
        jne bad
        mov ax, 0Bh                     ; from the centre (320,100): 160 and 50 rows of 16/8 mickeys
        int 33h
        mov bp, s_mickeys
        cmp cx, 160
        jne bad
        cmp dx, 100
        jne bad

        mov bx, ps2h                    ; the PS/2 BIOS's handler, then enabled
        mov ax, 0C207h
        int 15h
        mov bp, s_ps2
        jc bad
        mov ax, 0C200h
        mov bh, 1
        int 15h
        jc bad
wait2:  hlt
        cmp word [npk], 4
        jb wait2
        mov ax, 0C200h                  ; disabled again
        mov bh, 0
        int 15h
        mov si, packets
        mov di, want
        mov cx, 12
        mov bp, s_packets
check:  lodsw
        cmp ax, [di]
        jne bad
        add di, 2
        loop check

        mov byte [seen], 0              ; x's range 100-299: the picture's middle is 200
        mov cx, 100
        mov dx, 299
        mov ax, 7
        int 33h
wait3:  hlt
        test byte [seen], 1
        jz wait3
        mov ax, 3
        int 33h
        mov bp, s_range
        cmp cx, 200
        jne bad

        mov cx, 0                       ; all of x again; then (200,48), past y's range of 0-50
        mov dx, 639
        mov ax, 7
        int 33h
        mov cx, 0
        mov dx, 50
        mov ax, 8
        int 33h
        mov cx, 200
        mov dx, 60
        mov ax, 4
        int 33h
        mov ax, 3
        int 33h
        mov bp, s_set
        cmp cx, 200
        jne bad
        cmp dx, 48                      ; 50, clamped, in its cell
        jne bad

ok:     mov ah, 9
        mov dx, s_ok
        int 21h
        mov ax, 4C00h
        int 21h

bad:    mov dx, bp
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

graphics:
        mov ax, 13h
        int 10h
        push word 0A000h
        pop es
        xor di, di
        mov al, 1
        mov cx, 64000
        rep stosb
        xor ax, ax
        int 33h
        mov ax, 1
        int 33h
        mov cx, 200                     ; 640 across: pixel 100
        mov dx, 50
        mov ax, 4
        int 33h
        mov ax, 4C00h
        int 21h

hwcursor:
        xor ax, ax
        int 33h
        mov ax, 0Ah                     ; the hardware cursor in CGA's lines: the BIOS's 13-14
        mov bx, 1
        mov cx, 6
        mov dx, 7
        int 33h
        mov cx, 200                     ; cell (6,25)
        mov dx, 48
        mov ax, 4
        int 33h
        mov ax, 1
        int 33h
        mov ax, 4C00h
        int 21h

wheel:  push es
        mov ax, 40h
        mov es, ax
        mov ax, [es:6Ch]
        mov [t0], ax
        pop es
        xor ax, ax
        int 33h
        mov ax, 11h                     ; the WheelAPI: "WM", and a wheel
        int 33h
        mov bp, s_wapi
        cmp ax, 574Dh
        jne bad
        test cx, 1
        jz bad
        push cs
        pop es
        mov dx, handler
        mov cx, 80h                     ; the wheel alone
        mov ax, 0Ch
        int 33h
.w1:    hlt
        test byte [seen], 80h
        jz .w1
        mov bp, s_whandler
        cmp byte [hb + 1], 2
        jne bad
        xor cx, cx                      ; no handler: the next notches wait to be asked for
        mov ax, 0Ch
        int 33h
        mov cx, 9                       ; 494 ms
        call until
        mov ax, 3
        int 33h
        mov bp, s_w03
        cmp bh, 0FDh
        jne bad
        mov ax, 3                       ; read once: gone
        int 33h
        cmp bh, 0
        jne bad
        mov cx, 10                      ; 549 ms
        call until
        mov bx, 0FFFFh
        mov ax, 5
        int 33h
        mov bp, s_w05
        cmp bx, 5
        jne bad
        mov cx, 12                      ; 659 ms
        call until
        mov ax, 3
        int 33h
        mov bp, s_dspeed
        cmp cx, 400                     ; from 320: twice the 40
        jne bad
        mov ax, 0Bh
        int 33h
        mov bp, s_dmick
        cmp cx, 40                      ; the mickeys are what moved
        jne bad
        mov dx, 7FFFh
        mov ax, 13h
        int 33h
        mov cx, 16                      ; 879 ms
        call until
        mov ax, 3
        int 33h
        mov bp, s_dspeed
        cmp cx, 440
        jne bad
        jmp ok

until:  push es                         ; HLT until CX ticks have passed since the start
        mov ax, 40h
        mov es, ax
.w:     mov ax, [es:6Ch]
        sub ax, [t0]
        cmp ax, cx
        jae .done
        hlt
        jmp .w
.done:  pop es
        ret

; INT 33h's handler: the conditions gathered, the last position and buttons. DS is not ours here.
handler:
        or [cs:seen], al
        mov [cs:hx], cx
        mov [cs:hy], dx
        mov [cs:hb], bx
        retf

; The PS/2 BIOS's: status, x, y and z on the stack, the first pushed deepest.
ps2h:   push bp
        mov bp, sp
        push ax
        push bx
        mov bx, [cs:npk]
        cmp bx, 4
        jae .full
        imul bx, bx, 6
        mov ax, [bp + 12]
        mov [cs:packets + bx], ax
        mov ax, [bp + 10]
        mov [cs:packets + bx + 2], ax
        mov ax, [bp + 8]
        mov [cs:packets + bx + 4], ax
        inc word [cs:npk]
.full:  pop bx
        pop ax
        pop bp
        retf

t0      dw 0
seen    db 0
hx      dw 0
hy      dw 0
hb      dw 0
npk     dw 0
packets times 12 dw 0
; Up 5 (y counts up), the right button, back 4 and down 3 (both signs), the button up.
want    dw 08h, 10, 5,  0Ah, 0, 0,  3Ah, 0FCh, 0FDh,  08h, 0, 0
s_reset    db "reset did not answer FFFFh, 2 buttons$"
s_version  db "24h is not version 8.05$"
s_handler  db "the handler did not hear the click where it was$"
s_pos      db "03h disagrees with the handler$"
s_press    db "05h's count or place is wrong$"
s_mickeys  db "0Bh's mickeys are wrong$"
s_ps2      db "the PS/2 BIOS's packets are wrong$"
s_packets  db "a PS/2 packet is wrong$"
s_range    db "the picture does not span x's range$"
s_set      db "04h ignored y's range$"
s_wapi     db "11h is not the WheelAPI with a wheel$"
s_whandler db "the handler did not hear two notches in BH$"
s_w03      db "03h's BH is not the three notches, once$"
s_w05      db "05h with BX FFFFh is not the five notches$"
s_dspeed   db "the cursor did not move double above the threshold only$"
s_dmick    db "0Bh's mickeys were doubled$"
s_ok       db "MOUSE OK$"
