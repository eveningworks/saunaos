; emmwin.com -- our EMM386's answer to Windows' start-up broadcast (dosmach16.c, ems16.c, dos16.c's
; IOCTL), for tools/hostchecks/dos16_hostcheck.py, under the default manager (EMM386 with EMS). INT 2Fh
; 1605h for standard mode (DX bit 0) leaves DS:SI 0000:0000: it wants VCPI. For enhanced mode it hands
; back the routine that leaves V86 mode. EMMXXXX0's IOCTL 00h has bit 14 (4402h answers), and 4402h's
; question 01h gives the Global EMM Import: version 1, E000h's first 16-KiB frame of type 03h (EMS),
; the one before it 00h (none). A page of EMS holds "SAUNA" at E000:0; the routine with AX=0 succeeds
; (CF clear) and V86 mode is gone -- SMSW's PE clear -- and INT 67h answers 80h; called again with AX=0
; it fails (CF set). With AX=1 V86 mode is back (PE set), INT 67h answers, and E000:0 holds "SAUNA"
; again though the program wrote over it meanwhile, as Windows may. Last it runs itself with the tail X,
; which switches out and ends without switching back, as Windows' fatal exit does: DOS puts V86 mode and
; EMS back as that process ends, and the frame shows "SAUNA" again.
; Prints "EMMWIN OK" and ends with 0, or names the step that failed and ends with 1.
        bits 16
        cpu 386
        org 0x100

        cmp byte [0x80], 0              ; the tail X: out, and end there
        je main
        push ds
        xor ax, ax
        mov ds, ax
        xor si, si
        mov ax, 1605h
        xor dx, dx
        xor cx, cx
        int 2Fh
        mov ax, ds
        pop ds
        mov [sw], si
        mov [sw + 2], ax
        xor ax, ax
        cli
        call far [sw]
        sti
        mov ax, 4C00h
        int 21h

main:   mov ah, 4Ah                     ; 64 KiB: the rest for the child
        mov bx, 1000h
        int 21h

        mov dx, s_std                   ; standard mode: unanswered
        push ds
        xor ax, ax
        mov ds, ax
        xor si, si
        mov ax, 1605h
        mov dx, 1
        xor cx, cx
        xor bx, bx
        mov es, bx
        int 2Fh
        mov ax, ds
        pop ds
        mov dx, s_std
        or ax, si
        jnz bad

        push ds                         ; enhanced mode: DS:SI the switch, CX 0
        xor ax, ax
        mov ds, ax
        xor si, si
        mov ax, 1605h
        xor dx, dx
        xor cx, cx
        int 2Fh
        mov ax, ds
        pop ds
        mov dx, s_enh
        test cx, cx
        jnz bad
        mov [sw], si
        mov [sw + 2], ax
        or ax, si
        jz bad

        mov ax, 3D00h                   ; EMMXXXX0: IOCTL read and write supported
        mov dx, emmname
        int 21h
        mov dx, s_dev
        jc bad
        mov [handle], ax
        mov bx, ax
        mov ax, 4400h
        int 21h
        jc bad_dev
        test dx, 4000h
        jz bad_dev

        mov dx, s_import                ; 01h: the import's address and version 1
        mov byte [buf], 1
        mov ax, 4402h
        mov bx, [handle]
        mov cx, 6
        mov dx, buf
        int 21h
        mov dx, s_import
        jc bad
        cmp ax, 6
        jne bad
        cmp word [buf + 4], 1
        jne bad
        mov eax, [buf]
        shr eax, 4
        mov es, ax
        mov di, [buf]
        and di, 0Fh
        cmp word es:[di + 4], 1         ; the structure's version
        jne bad
        cmp byte es:[di + 0Ah + 56 * 6], 03h   ; E000h: an EMS frame, its physical page 0
        jne bad
        cmp byte es:[di + 0Ah + 56 * 6 + 4], 0
        jne bad
        cmp byte es:[di + 0Ah + 55 * 6], 00h   ; DC00h: none
        jne bad
        mov ah, 3Eh
        mov bx, [handle]
        int 21h

        mov dx, s_ems                   ; a page of EMS, "SAUNA" at E000:0
        mov ah, 43h
        mov bx, 1
        int 67h
        test ah, ah
        jnz bad
        mov [emsh], dx
        mov ax, 4400h
        xor bx, bx
        int 67h
        test ah, ah
        jnz bad
        mov ax, 0E000h
        mov es, ax
        xor di, di
        mov si, sauna
        mov cx, 5
        rep movsb

        mov dx, s_out                   ; out of V86 mode
        xor ax, ax
        cli
        call far [sw]
        sti
        jc bad
        smsw ax                         ; real mode: PE clear
        test al, 1
        jnz bad
        mov ah, 40h
        int 67h
        cmp ah, 80h
        jne bad
        mov ax, 0E000h                  ; Windows' to use meanwhile
        mov es, ax
        mov dword es:[0], 'XXXX'

        mov dx, s_twice                 ; out again: no change to make
        xor ax, ax
        cli
        call far [sw]
        sti
        jnc bad

        mov dx, s_back                  ; back: V86 mode, EMS, the frame as it was
        mov ax, 1
        cli
        call far [sw]
        sti
        jc bad
        smsw ax                         ; V86 mode: PE set
        test al, 1
        jz bad
        mov ah, 40h
        int 67h
        test ah, ah
        jnz bad
        mov ax, 0E000h
        mov es, ax
        xor di, di
        mov si, sauna
        mov cx, 5
        repe cmpsb
        jne bad

        mov dx, s_child                 ; a child switches out and ends there
        mov [pb + 4], cs
        mov [pb + 8], cs
        mov [pb + 12], cs
        mov [save_sp], sp
        push cs
        pop es                          ; ES:BX the parameter block
        mov ax, 4B00h
        mov bx, pb
        mov dx, self
        int 21h
        mov ax, cs
        mov ds, ax
        mov es, ax
        cli
        mov ss, ax
        mov sp, [save_sp]
        sti
        mov dx, s_child
        jc bad
        smsw ax                         ; V86 mode, EMS and the frame back as it ended
        test al, 1
        jz bad
        mov ah, 40h
        int 67h
        test ah, ah
        jnz bad
        mov ax, 0E000h
        mov es, ax
        xor di, di
        mov si, sauna
        mov cx, 5
        repe cmpsb
        jne bad

        mov ah, 45h
        mov dx, [emsh]
        int 67h

        mov ah, 9
        mov dx, s_ok
        int 21h
        mov ax, 4C00h
        int 21h

bad_dev:
        mov dx, s_dev
bad:    mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

sw      dd 0
save_sp dw 0
pb      dw 0, tail, 0, 5Ch, 0, 6Ch, 0   ; EXEC: this environment, the tail, the two FCBs
tail    db 2, ' X', 13
self    db 'EMMWIN.COM', 0
handle  dw 0
emsh    dw 0
buf     times 8 db 0
emmname db 'EMMXXXX0', 0
sauna   db 'SAUNA'
s_ok    db 'EMMWIN OK', 13, 10, '$'
s_std   db 'standard mode was answered', 13, 10, '$'
s_enh   db 'no switch for enhanced mode', 13, 10, '$'
s_dev   db 'EMMXXXX0 has no IOCTL read', 13, 10, '$'
s_import db 'no Global EMM Import', 13, 10, '$'
s_ems   db 'EMS refused a page', 13, 10, '$'
s_out   db 'the switch out failed', 13, 10, '$'
s_twice db 'the switch out twice succeeded', 13, 10, '$'
s_back  db 'the switch back failed, or EMS is not back', 13, 10, '$'
s_child db 'a child that switched out left V86 mode or EMS off', 13, 10, '$'
