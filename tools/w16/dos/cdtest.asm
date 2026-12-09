; cdtest.com -- MSCDEX and the CD-ROM drive a DOS program finds (userland/utils/w16/cdrom16.c), for
; tools/hostchecks/dos16_hostcheck.py, run with a made disc in D: (dos16_check --cd). It prints:
;   DRIVES n L       1500h: how many CD-ROM drives, the first's letter
;   VER 0215         150Ch: MSCDEX's version
;   CD L 5AD8 ADAD   150Bh: drive L is one
;   TRACKS a-b mm:ss:ff   IOCTL input 0Ah: the first and last track, the lead-out
;   Tn mm:ss:ff A|D  IOCTL input 0Bh: each track's start, audio or data
;   LABEL xxxxxxxx   READ LONG of sector 16, cooked: the volume's label
;   VTOC 01          1505h: the primary descriptor, read through MSCDEX's own call
; With a command tail of P it then plays track 2 for about a second (PLAY AUDIO to track 3's start),
; and prints where the Q channel says the music is, pauses (STOP AUDIO) and reads the audio status,
; resumes, plays on to about two seconds, and stops twice:
;   Q 02 01 00:00    the track (BCD), the index, the minutes and seconds into it -- 00:00 or 00:01
;   BUSY 1           the request's busy bit while it plays
;   PAUSED 1         IOCTL input 0Fh after one STOP AUDIO
;   RESUMED 1        busy again after RESUME AUDIO
;   STOPPED 0 0      after two STOPs: not paused, not busy
; then CD OK. Anything unexpected prints FAIL and the step, and ends with 1.
        bits 16
        org 0x100

start:
        mov ax, 1500h                   ; how many CD-ROM drives
        xor bx, bx
        int 2Fh
        mov [drive], cx
        mov dx, m_drives
        call puts
        mov al, bl
        call dec2
        call space
        mov al, cl
        add al, 'A'
        call putc
        call crlf
        test bx, bx
        jz near fail_drives

        mov ax, 150Ch                   ; the version
        xor bx, bx
        int 2Fh
        mov dx, m_ver
        call puts
        mov ax, bx
        call hex4
        call crlf

        mov ax, 150Bh                   ; is it one?
        mov cx, [drive]
        int 2Fh
        push bx
        push ax
        mov dx, m_cd
        call puts
        mov al, [drive]
        add al, 'A'
        call putc
        call space
        pop ax
        call hex4
        call space
        pop ax
        call hex4
        call crlf

        mov byte [ctl], 0Ah             ; the disc: its tracks and lead-out
        mov cx, 7
        call ioctl_in
        jc near fail_ioctl
        mov dx, m_tracks
        call puts
        mov al, [ctl + 1]
        mov [first], al
        call dec2
        mov al, '-'
        call putc
        mov al, [ctl + 2]
        mov [last], al
        call dec2
        call space
        mov si, ctl + 3
        call msf
        call crlf

        mov al, [first]                 ; each track
.track: mov [ctl + 1], al
        mov byte [ctl], 0Bh
        mov cx, 7
        call ioctl_in
        jc near fail_ioctl
        mov al, 'T'
        call putc
        mov al, [ctl + 1]
        call dec1
        call space
        mov si, ctl + 2
        call msf
        call space
        mov al, 'A'
        test byte [ctl + 6], 40h
        jz .audio
        mov al, 'D'
.audio: call putc
        call crlf
        mov al, [ctl + 1]
        inc al
        cmp al, [last]
        jbe .track

        mov byte [req], 1Bh             ; READ LONG: sector 16, cooked, HSG
        mov byte [req + 2], 128
        mov byte [req + 0Dh], 0
        mov word [req + 0Eh], buf
        mov [req + 10h], cs
        mov word [req + 12h], 1
        mov dword [req + 14h], 16
        mov byte [req + 18h], 0
        call request
        jc near fail_read
        cmp dword [buf + 1], 'CD00'
        jne near fail_read
        mov dx, m_label
        call puts
        mov si, buf + 40
        mov cx, 8
.label: lodsb
        call putc
        loop .label
        call crlf

        mov ax, 1505h                   ; the volume descriptor, MSCDEX's own way
        mov cx, [drive]
        xor dx, dx
        mov bx, buf
        push cs
        pop es
        int 2Fh
        jc near fail_vtoc
        push ax
        mov dx, m_vtoc
        call puts
        pop ax
        call hex2
        call crlf

        cmp byte [80h], 2               ; " P": the music
        jb near done
        cmp byte [82h], 'P'
        jne near done

        mov byte [ctl], 0Bh             ; track 2's start and track 3's
        mov byte [ctl + 1], 2
        mov cx, 7
        call ioctl_in
        jc near fail_ioctl
        mov eax, [ctl + 2]
        mov [t2], eax
        mov byte [ctl], 0Bh
        mov byte [ctl + 1], 3
        mov cx, 7
        call ioctl_in
        jc near fail_ioctl
        mov eax, [ctl + 2]
        mov [t3], eax

        mov byte [req + 2], 132         ; PLAY AUDIO, Red Book: from track 2 for 150 frames, 2 s
        mov byte [req + 0Dh], 1
        mov eax, [t2]
        mov [req + 0Eh], eax
        mov dword [req + 12h], 150
        call request
        jc near fail_play
        mov cx, 18                      ; a second, by the BIOS's ticks
        call ticks
        mov byte [ctl], 0Ch             ; the Q channel
        mov cx, 11
        call ioctl_in
        jc near fail_ioctl
        mov dx, m_q
        call puts
        mov al, [ctl + 2]
        call hex2
        call space
        mov al, [ctl + 3]
        call hex2
        call space
        mov al, [ctl + 4]
        call dec2
        mov al, ':'
        call putc
        mov al, [ctl + 5]
        call dec2
        call crlf
        mov dx, m_busy
        call puts
        mov al, [req + 4]               ; the IOCTL's status, high byte: busy is bit 1
        shr al, 1
        and al, 1
        call dec1
        call crlf

        mov byte [req + 2], 133         ; STOP AUDIO: a pause
        call request
        mov byte [ctl], 0Fh
        mov cx, 11
        call ioctl_in
        jc near fail_ioctl
        mov dx, m_paused
        call puts
        mov al, [ctl + 1]
        and al, 1
        call dec1
        call crlf

        mov byte [req + 2], 136         ; RESUME AUDIO
        call request
        jc near fail_play
        mov dx, m_resumed
        call puts
        mov al, [req + 4]
        shr al, 1
        and al, 1
        call dec1
        call crlf
        mov cx, 9                       ; half a second more
        call ticks

        mov byte [req + 2], 133         ; STOP twice: paused, then stopped
        call request
        mov byte [req + 2], 133
        call request
        mov byte [ctl], 0Fh
        mov cx, 11
        call ioctl_in
        mov dx, m_stopped
        call puts
        mov al, [ctl + 1]
        and al, 1
        call dec1
        call space
        mov al, [req + 4]
        shr al, 1
        and al, 1
        call dec1
        call crlf

done:   mov dx, m_ok
        call puts
        mov ax, 4C00h
        int 21h

fail_drives: mov dx, f_drives
        jmp fail
fail_ioctl: mov dx, f_ioctl
        jmp fail
fail_read: mov dx, f_read
        jmp fail
fail_vtoc: mov dx, f_vtoc
        jmp fail
fail_play: mov dx, f_play
fail:   call puts
        mov ax, 4C01h
        int 21h

; IOCTL input with the control block `ctl`, CX bytes: CF on an error status.
ioctl_in:
        mov byte [req], 1Bh
        mov byte [req + 2], 3
        mov word [req + 0Eh], ctl
        mov [req + 10h], cs
        mov [req + 12h], cx
        ; fall through
; The request `req` for the drive, through 1510h: CF when its status says an error.
request:
        push es
        push cs
        pop es
        mov ax, 1510h
        mov cx, [drive]
        mov bx, req
        int 2Fh
        pop es
        test byte [req + 4], 80h
        jz .ok
        stc
        ret
.ok:    clc
        ret

; CX of the BIOS's ticks, waited out.
ticks:  push ds
        mov ax, 40h
        mov ds, ax
.next:  mov ax, [6Ch]
.same:  sti
        hlt
        cmp ax, [6Ch]
        je .same
        loop .next
        pop ds
        ret

; A Red Book address at SI (frame, second, minute) as mm:ss:ff.
msf:    mov al, [si + 2]
        call dec2
        mov al, ':'
        call putc
        mov al, [si + 1]
        call dec2
        mov al, ':'
        call putc
        mov al, [si]
        jmp dec2

puts:   mov ah, 9
        int 21h
        ret
putc:   push dx
        mov dl, al
        mov ah, 2
        int 21h
        pop dx
        ret
space:  mov al, ' '
        jmp putc
crlf:   mov al, 13
        call putc
        mov al, 10
        jmp putc
dec1:   add al, '0'
        jmp putc
dec2:   xor ah, ah
        mov dl, 10
        div dl
        push ax
        add al, '0'
        call putc
        pop ax
        mov al, ah
        jmp dec1
hex4:   push ax
        mov al, ah
        call hex2
        pop ax
hex2:   push ax
        shr al, 4
        call hex1
        pop ax
hex1:   and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe putc
        add al, 7
        jmp putc

m_drives  db 'DRIVES $'
m_ver     db 'VER $'
m_cd      db 'CD $'
m_tracks  db 'TRACKS $'
m_label   db 'LABEL $'
m_vtoc    db 'VTOC $'
m_q       db 'Q $'
m_busy    db 'BUSY $'
m_paused  db 'PAUSED $'
m_resumed db 'RESUMED $'
m_stopped db 'STOPPED $'
m_ok      db 'CD OK$'
f_drives  db 'FAIL no CD-ROM drive$'
f_ioctl   db 'FAIL IOCTL$'
f_read    db 'FAIL READ LONG$'
f_vtoc    db 'FAIL 1505h$'
f_play    db 'FAIL PLAY$'

drive   dw 0
first   db 0
last    db 0
t2      dd 0
t3      dd 0
ctl     times 16 db 0
req     times 32 db 0
buf     times 2352 db 0
