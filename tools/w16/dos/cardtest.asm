; cardtest.com -- the sound card a program's settings choose (userland/utils/w16/sb16.c, dosmach16.c),
; found the way games found one, for tools/hostchecks/dos16_hostcheck.py: the BLASTER variable, the
; DSP's reset and version (E1h), an AdLib's timer detection and OPL2 against OPL3 by the status port's
; bits 1-2, the MPU-401's reset acknowledgement, and the mixer -- the SB Pro's master register (22h)
; written and read back, and the SB16's own 30h. A line each; ends 0.
        bits 16
        org 0x100

%macro say 1
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro

start:
; --- BLASTER ---------------------------------------------------------------------------------
        say m_blaster
        mov es, [2Ch]                   ; the environment
        xor di, di
.var:   cmp byte [es:di], 0
        je .none
        mov si, blaster
        mov cx, 8
        push di
        repe cmpsb
        je .found
        pop di
.skip:  inc di                          ; on to the next string
        cmp byte [es:di - 1], 0
        jne .skip
        jmp .var
.found: add sp, 2
.print: mov dl, [es:di]
        test dl, dl
        jz .done
        mov ah, 2
        int 21h
        inc di
        jmp .print
.none:  say m_none
.done:  say m_crlf

; --- the DSP ---------------------------------------------------------------------------------
        say m_dsp
        mov dx, 226h
        mov al, 1
        out dx, al
        in al, dx                       ; a few microseconds
        in al, dx
        in al, dx
        xor al, al
        out dx, al
        mov cx, 200
.poll:  mov dx, 22Eh
        in al, dx
        test al, 80h
        jnz .ready
        loop .poll
        jmp .nodsp
.ready: mov dx, 22Ah
        in al, dx
        cmp al, 0AAh
        jne .nodsp
        mov al, 0E1h
        call dsp_out
        call dsp_in
        add al, '0'
        mov dl, al
        mov ah, 2
        int 21h
        mov dl, '.'
        int 21h
        call dsp_in
        call hexb
        jmp .dspend
.nodsp: say m_none
.dspend:
        say m_crlf

; --- the FM chip -----------------------------------------------------------------------------
        say m_fm
        mov ax, 0460h                   ; both timers masked, then the flags reset
        call opl
        mov ax, 0480h
        call opl
        mov dx, 388h
        in al, dx
        mov [s1], al
        mov ax, 02FFh                   ; timer 1 at FFh, started
        call opl
        mov ax, 0421h
        call opl
        mov cx, 200                     ; 200 reads: over the 80 microseconds it takes
.wait:  in al, dx
        loop .wait
        in al, dx
        mov [s2], al
        mov ax, 0460h
        call opl
        mov ax, 0480h
        call opl
        mov al, [s1]
        and al, 0E0h
        jnz .nofm
        mov al, [s2]
        and al, 0E0h
        cmp al, 0C0h
        jne .nofm
        test byte [s1], 06h             ; bits 1-2: set on an OPL2
        jz .opl3
        say m_opl2
        jmp .fmend
.opl3:  say m_opl3
        jmp .fmend
.nofm:  say m_none
.fmend: say m_crlf

; --- the MPU-401 -----------------------------------------------------------------------------
        say m_mpu
        mov dx, 331h
        mov al, 0FFh
        out dx, al
        mov cx, 100
.mpoll: in al, dx
        test al, 80h
        jz .mread
        loop .mpoll
        jmp .nompu
.mread: mov dx, 330h
        in al, dx
        cmp al, 0FEh
        jne .nompu
        say m_yes
        jmp .mpuend
.nompu: say m_none
.mpuend:
        say m_crlf

; --- the mixer -------------------------------------------------------------------------------
        say m_mixer
        mov dx, 224h
        mov al, 22h
        out dx, al
        inc dx
        mov al, 0CCh
        out dx, al
        in al, dx
        call hexb
        say m_sp
        mov dx, 224h
        mov al, 30h
        out dx, al
        inc dx
        in al, dx
        call hexb
        say m_crlf
        mov ax, 4C00h
        int 21h

; AL to the DSP, when it is ready
dsp_out:
        push ax
        mov dx, 22Ch
.w:     in al, dx
        test al, 80h
        jnz .w
        pop ax
        out dx, al
        ret
; A byte from the DSP, when one is there
dsp_in:
        mov dx, 22Eh
.w:     in al, dx
        test al, 80h
        jz .w
        mov dx, 22Ah
        in al, dx
        ret

; OPL register AH := AL, with the AdLib's delays
opl:
        push ax
        mov dx, 388h
        mov al, ah
        out dx, al
        in al, dx
        in al, dx
        in al, dx
        in al, dx
        in al, dx
        in al, dx
        pop ax
        inc dx
        out dx, al
        mov cx, 35
.d:     in al, dx
        loop .d
        mov dx, 388h
        ret

hexb:                                   ; AL as two hex digits
        push ax
        shr al, 4
        call .nib
        pop ax
        and al, 0Fh
.nib:   add al, '0'
        cmp al, '9'
        jbe .d
        add al, 7
.d:     mov dl, al
        mov ah, 2
        int 21h
        ret

blaster  db "BLASTER="
s1       db 0
s2       db 0
m_blaster db "BLASTER $"
m_dsp    db "DSP $"
m_fm     db "FM $"
m_mpu    db "MPU $"
m_mixer  db "MIXER $"
m_none   db "none$"
m_yes    db "yes$"
m_opl2   db "OPL2$"
m_opl3   db "OPL3$"
m_sp     db " $"
m_crlf   db 13, 10, "$"
