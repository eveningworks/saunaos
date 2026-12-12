; emstest.com -- LIM EMS 4.0 (userland/utils/w16/ems16.c) and the extended-memory budget XMS shares
; with it (dosmach16.c), for tools/hostchecks/dos16_hostcheck.py. Prints XMS 08h's free KB; finds the
; driver both ways programs do -- EMMXXXX0 at offset 0Ah of INT 67h's segment, and EMMXXXX0 opened
; as a file that IOCTL 4400h calls a device and 4407h ready -- and prints "NO EMS" and ends 0 when
; both say it is not there (they must agree). Then: the status, the version, the frame at E000h, the
; page counts (printed); 64 KiB of XMS taken and given back; four pages allocated; a page written
; through the frame, another mapped over it and back (copy-on-map keeps both), 50h mapping two at
; once, 57h moving bytes into a mapped page (seen through the frame) and out of one and exchanging a
; word with one, a handle's name
; found again, the mappable array, a reallocation to eight pages with XMS's free KB printed again (the
; budget is shared), and the handle freed. Prints "EMS OK" and ends 0, or names the step that failed
; and ends 1.
        bits 16
        org 0x100

%macro say 1
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro
%macro step 1
        mov word [cur], %1
%endmacro
%macro ems 0
        int 67h
        test ah, ah
        jnz bad
%endmacro

start:
        mov ax, 4310h                   ; XMS's entry, and what it has free
        int 2Fh
        mov [xms], bx
        mov [xms + 2], es
        call xms_free

        step s_detect                   ; the device name in INT 67h's segment
        mov ax, 3567h
        int 21h
        mov di, 0Ah
        mov si, emmname
        mov cx, 8
        cld
        repe cmpsb
        setz byte [by_vec]
        step s_open                     ; ...and the device opened by name
        mov ax, 3D00h
        mov dx, emmname
        int 21h
        jc .closed
        mov bx, ax
        mov ax, 4400h
        int 21h
        jc bad
        test dl, 80h                    ; a device, not a file of that name
        jz bad
        mov ax, 4407h
        int 21h
        jc bad
        cmp al, 0FFh
        jne bad
        mov ah, 3Eh
        int 21h
        mov byte [by_open], 1
.closed:
        mov al, [by_vec]
        cmp al, [by_open]
        jne bad
        test al, al
        jnz have_ems
        say m_none
        mov ax, 4C00h
        int 21h

have_ems:
        step s_status
        mov ah, 40h
        ems
        step s_version
        mov ah, 46h
        ems
        cmp al, 40h
        jne bad
        step s_frame
        mov ah, 41h
        ems
        cmp bx, 0E000h
        jne bad
        step s_counts
        mov ah, 42h
        ems
        push bx
        push dx
        say m_ems
        pop ax
        call hex
        say m_sp
        pop ax
        call hex
        say m_crlf

        step s_xms                      ; 64 KiB of XMS, held a moment
        mov ah, 09h
        mov dx, 64
        call far [xms]
        cmp ax, 1
        jne bad
        mov ah, 0Ah
        call far [xms]
        cmp ax, 1
        jne bad

        step s_alloc
        mov ah, 43h
        mov bx, 4
        ems
        mov [handle], dx
        mov [mv_in_h], dx               ; 57h's structures: the handle, and this program's segment
        mov [mv_out_h], dx
        mov [mv_in + 9], cs
        mov [mv_out + 16], cs
        mov [mv_x_h], dx
        mov [mv_x + 16], cs

        step s_map                      ; page 0 at frame page 0, written
        mov ax, 4400h
        xor bx, bx
        mov dx, [handle]
        ems
        push ds
        mov ax, 0E000h
        mov ds, ax
        mov word [0], 1234h
        mov word [3FFEh], 5678h
        pop ds
        step s_remap                    ; page 1 over it: fresh, then written
        mov ax, 4400h
        mov bx, 1
        mov dx, [handle]
        ems
        push ds
        mov ax, 0E000h
        mov ds, ax
        cmp word [0], 0
        mov word [0], 9ABCh
        pop ds
        jne bad
        step s_back                     ; page 0 back: what was written before the remap
        mov ax, 4400h
        xor bx, bx
        mov dx, [handle]
        ems
        push ds
        mov ax, 0E000h
        mov ds, ax
        cmp word [0], 1234h
        jne .bad0
        cmp word [3FFEh], 5678h
.bad0:  pop ds
        jne bad
        step s_phys1                    ; page 1 at frame page 1: E400h
        mov ax, 4401h
        mov bx, 1
        mov dx, [handle]
        ems
        push ds
        mov ax, 0E400h
        mov ds, ax
        cmp word [0], 9ABCh
        pop ds
        jne bad

        step s_multi                    ; 50h: pages 2 and 3 at frame pages 2 and 3
        mov ax, 5000h
        mov cx, 2
        mov dx, [handle]
        mov si, pairs
        ems
        step s_move                     ; 57h: 16 bytes from here into page 3 at 10h, seen at EC00:0010
        mov ax, 5700h
        mov si, mv_in
        ems
        push ds
        pop es
        mov ax, 0EC00h
        push ds
        mov ds, ax
        mov si, 10h
        mov di, movedata
        mov cx, 16
        repe cmpsb
        pop ds
        jne bad
        step s_moveout                  ; ...and page 0's first word out to here
        mov ax, 5700h
        mov si, mv_out
        ems
        cmp word [got], 1234h
        jne bad
        step s_xchg                     ; ...and a word here exchanged with page 0's, mapped: both sides seen
        mov ax, 5701h
        mov si, mv_x
        ems
        cmp word [xword], 1234h
        jne bad
        push ds
        mov ax, 0E000h
        mov ds, ax
        cmp word [0], 0AAAAh
        mov word [0], 1234h             ; put back for the reallocation's check
        pop ds
        jne bad

        step s_name                     ; a name, and the handle found by it
        mov ax, 5301h
        mov dx, [handle]
        mov si, hname
        ems
        mov ax, 5401h
        mov si, hname
        ems
        cmp dx, [handle]
        jne bad
        step s_array                    ; 58h: the frame's four pages, E000h-EC00h as physical pages 0-3 --
        push ds                         ; ours alone, or EMM386's with its conventional pages beside them
        pop es
        mov ax, 5800h
        mov di, array
        ems
        cmp cx, 4
        jb bad
        cmp cx, 64
        ja bad
        mov si, array
.find:  cmp word [si], 0E000h
        je .frame
        add si, 4
        loop .find
        jmp bad
.frame: cmp cx, 4
        jb bad
        xor bx, bx
.pages: mov ax, bx
        shl ax, 10
        add ax, 0E000h
        cmp [si], ax
        jne bad
        cmp [si + 2], bx
        jne bad
        add si, 4
        inc bx
        cmp bx, 4
        jb .pages

        step s_realloc                  ; eight pages now, page 0 kept
        mov ah, 51h
        mov bx, 8
        mov dx, [handle]
        ems
        cmp bx, 8
        jne bad
        mov ah, 4Ch
        mov dx, [handle]
        ems
        cmp bx, 8
        jne bad
        call xms_free                   ; XMS's free KB: less what EMS holds
        mov ax, 4400h
        xor bx, bx
        mov dx, [handle]
        ems
        push ds
        mov ax, 0E000h
        mov ds, ax
        cmp word [0], 1234h
        pop ds
        jne bad

        step s_free
        mov ah, 45h
        mov dx, [handle]
        ems
        mov ah, 4Ch                     ; gone: an invalid handle now
        mov dx, [handle]
        int 67h
        cmp ah, 83h
        jne bad
        say m_ok
        mov ax, 4C00h
        int 21h

bad:
        say m_fail
        mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; "XMS xxxx": 08h's total free, in KB
xms_free:
        mov ah, 08h
        call far [xms]
        push dx
        say m_xms
        pop ax
        call hex
        say m_crlf
        ret

hex:                                    ; AX as four hex digits
        mov cx, 4
.l:     rol ax, 4
        push ax
        and al, 0Fh
        add al, '0'
        cmp al, '9'
        jbe .d
        add al, 7
.d:     mov dl, al
        mov ah, 2
        int 21h
        pop ax
        loop .l
        ret

; --- data ----------------------------------------------------------------------------------

emmname  db "EMMXXXX0", 0
hname    db "EMSTEST", 0
by_vec   db 0
by_open  db 0
xms      dd 0
handle   dw 0
cur      dw 0
got      dw 0
pairs    dw 2, 2, 3, 3                  ; (logical, physical) pairs
movedata db "copied by EMS 57"
mv_in    dd 16                          ; 57h: the length, then the source, then the destination
         db 0                           ; conventional
         dw 0, movedata, 0              ; handle, offset, segment (patched)
         db 1                           ; expanded
mv_in_h  dw 0, 10h, 3                   ; handle (patched), offset, page
mv_out   dd 2
         db 1
mv_out_h dw 0, 0, 0                     ; page 0 at offset 0
         db 0
         dw 0, got, 0                   ; to `got` here (segment patched)
mv_x     dd 2                           ; 5701h: page 0's first word and `xword`
         db 1
mv_x_h   dw 0, 0, 0
         db 0
         dw 0, xword, 0
xword    dw 0AAAAh
array    times 256 db 0      ; 58h's pairs: EMM386 lists up to 64

m_xms    db "XMS $"
m_ems    db "EMS $"
m_sp     db " $"
m_crlf   db 13, 10, "$"
m_none   db "NO EMS", 13, 10, "$"
m_ok     db "EMS OK", 13, 10, "$"
m_fail   db "FAILED: $"
s_detect  db "detect by the vector", 13, 10, "$"
s_open    db "detect by name", 13, 10, "$"
s_status  db "status", 13, 10, "$"
s_version db "version", 13, 10, "$"
s_frame   db "frame", 13, 10, "$"
s_counts  db "counts", 13, 10, "$"
s_xms     db "xms", 13, 10, "$"
s_alloc   db "allocate", 13, 10, "$"
s_map     db "map", 13, 10, "$"
s_remap   db "remap", 13, 10, "$"
s_back    db "map back", 13, 10, "$"
s_phys1   db "frame page 1", 13, 10, "$"
s_multi   db "map multiple", 13, 10, "$"
s_move    db "move in", 13, 10, "$"
s_moveout db "move out", 13, 10, "$"
s_xchg    db "exchange", 13, 10, "$"
s_name    db "name", 13, 10, "$"
s_array   db "mappable array", 13, 10, "$"
s_realloc db "reallocate", 13, 10, "$"
s_free    db "deallocate", 13, 10, "$"
