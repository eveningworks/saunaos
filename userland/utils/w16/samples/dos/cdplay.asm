; cdplay.com -- a CD player, as DOS programs drove the drive through MSCDEX (userland/utils/w16/cdrom16.c):
; it lists the disc's tracks (INT 2Fh 1510h: IOCTL input 0Ah and 0Bh), plays from the first audio track
; to the end of the disc (PLAY AUDIO), and shows where the music is from the Q channel, a line rewritten.
; N plays the next track, P pauses and resumes (STOP AUDIO, RESUME AUDIO), Esc stops it and ends.
; Put /usr/share/w16/dos/musicdisc.cue in the DOS window's CD drive first (Drives), or give the program a CD.
        bits 16
        org 0x100

start:
        mov ax, 1500h
        xor bx, bx
        int 2Fh
        test bx, bx
        jnz .drive
        mov dx, m_nodrive
        jmp quit
.drive: mov [drive], cx
        mov byte [ctl], 0Ah             ; the disc: first and last track
        mov cx, 7
        call ioctl_in
        jnc .disc
        mov dx, m_nodisc
        jmp quit
.disc:  mov al, [ctl + 1]
        mov [first], al
        mov al, [ctl + 2]
        mov [last], al
        mov eax, [ctl + 3]
        mov [leadout], eax
        mov dx, m_head
        call puts
        mov al, [first]                 ; each track: its number, its kind, where it starts
.list:  mov [trk], al
        call track
        jc .next
        mov dx, m_track
        call puts
        mov al, [trk]
        call dec2
        mov dx, m_audio
        test byte [ctl + 6], 40h
        jz .kind
        mov dx, m_data
.kind:  call puts
        mov si, ctl + 2
        call msf
        call crlf
        cmp byte [audio1], 0
        jne .next
        test byte [ctl + 6], 40h
        jnz .next
        mov al, [trk]
        mov [audio1], al
.next:  mov al, [trk]
        inc al
        cmp al, [last]
        jbe .list
        mov al, [audio1]
        test al, al
        jnz .play
        mov dx, m_noaudio
        jmp quit
.play:  mov dx, m_keys
        call puts
        mov al, [audio1]
        call play_from

.loop:  mov ah, 1                       ; a key?
        int 16h
        jz .show
        xor ah, ah
        int 16h
        cmp al, 27
        je .esc
        or al, 20h
        cmp al, 'n'
        je .skip
        cmp al, 'p'
        jne .show
        mov byte [req + 2], 136         ; resume, if paused; else pause
        cmp byte [paused], 0
        jne .pp
        mov byte [req + 2], 133
.pp:    call request
        xor byte [paused], 1
        jmp .show
.skip:  mov al, [now]
        inc al
        cmp al, [last]
        ja .show
        mov [paused], byte 0
        call play_from
.show:  mov byte [ctl], 0Ch             ; the Q channel: the track and the time into it
        mov cx, 11
        call ioctl_in
        jc .wait
        mov al, [ctl + 2]               ; BCD: tens into AH, units in AL, then AH*10+AL
        mov ah, al
        shr ah, 4
        and al, 0Fh
        aad
        mov [now], al
        mov al, 13
        call putc
        mov dx, m_playing
        cmp byte [paused], 0
        je .say
        mov dx, m_paused
.say:   call puts
        mov al, [now]
        call dec2
        mov al, ' '
        call putc
        mov al, [ctl + 4]
        call dec2
        mov al, ':'
        call putc
        mov al, [ctl + 5]
        call dec2
        mov byte [ctl], 0Fh             ; still playing? the status says busy while it does
        mov cx, 11
        call ioctl_in
        test byte [req + 4], 2
        jnz .wait
        cmp byte [paused], 0
        jne .wait
        mov dx, m_end
        jmp quit
.wait:  sti
        hlt
        jmp .loop
.esc:   mov byte [req + 2], 133         ; stopped: a pause, then a stop
        call request
        call request
        mov dx, m_stopped
quit:   call puts
        mov ax, 4C00h
        int 21h

; Plays track AL to the end of the disc.
play_from:
        mov [now], al
        mov [trk], al
        call track
        mov eax, [ctl + 2]              ; Red Book start -> sectors: the count is the end less the start
        call frames
        mov ebx, eax
        mov eax, [leadout]
        call frames
        sub eax, ebx
        mov [req + 12h], eax
        mov eax, [ctl + 2]
        mov [req + 0Eh], eax
        mov byte [req], 1Bh
        mov byte [req + 2], 132
        mov byte [req + 0Dh], 1         ; Red Book addressing
        jmp request

; Track [trk]'s start and kind into ctl: CF when there is no such track.
track:  mov byte [ctl], 0Bh
        mov al, [trk]
        mov [ctl + 1], al
        mov cx, 7
        ; fall through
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

; EAX, a Red Book address (frame, second, minute), as frames.
frames: movzx ecx, al
        movzx edx, ah
        imul edx, edx, 75
        add ecx, edx
        shr eax, 16
        and eax, 0FFh
        imul eax, eax, 4500
        add eax, ecx
        ret

; A Red Book address at SI as mm:ss.
msf:    mov al, [si + 2]
        call dec2
        mov al, ':'
        call putc
        mov al, [si + 1]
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
crlf:   mov al, 13
        call putc
        mov al, 10
        jmp putc
dec2:   xor ah, ah
        mov dl, 10
        div dl
        push ax
        add al, '0'
        call putc
        pop ax
        mov al, ah
        add al, '0'
        jmp putc

m_nodrive db 'No CD-ROM drive: give the program a CD, or open Drives in its window.', 13, 10, '$'
m_nodisc  db 'The CD-ROM drive is empty: put a disc in with Drives.', 13, 10, '$'
m_noaudio db 'The disc has no audio tracks.', 13, 10, '$'
m_head    db 'CD player -- the disc:', 13, 10, '$'
m_track   db '  Track $'
m_audio   db '  audio  starts $'
m_data    db '  data   starts $'
m_keys    db 13, 10, 'N plays the next track, P pauses, Esc stops.', 13, 10, '$'
m_playing db 'Playing track $'
m_paused  db 'Paused  track $'
m_end     db 13, 10, 'The disc has played to its end.', 13, 10, '$'
m_stopped db 13, 10, 'Stopped.', 13, 10, '$'

drive   dw 0
first   db 0
last    db 0
trk     db 0
now     db 0
audio1  db 0
paused  db 0
leadout dd 0
ctl     times 16 db 0
req     times 32 db 0
