; sbdemo.com -- the sound hardware a DOS game drives: the Sound Blaster 16's DSP and mixer, the PC
; speaker, digital sound through DMA (8-bit, 16-bit and ADPCM), the OPL3's FM, and MIDI through the
; MPU-401 and the DSP -- each played for a moment, with a line saying what. The tail's first letter
; runs one part: D (the card's answers, the OPL's detection, and port reads taking the ISA bus's
; microsecond), S (the speaker, 1000 Hz), P (8-bit DMA, 441 Hz: a single block, then
; auto-init blocks ended by DAh), W (16-bit stereo DMA, 882 Hz), F (FM, A440, on any AdLib), A, B
; or C (4-, 2.6- and 2-bit ADPCM at 4000 Hz: 250, 166.7 and 1000 Hz), M (the MPU-401's answers, then a
; flute's A440 through it in UART mode), I (its A220 through the DSP's MIDI commands) or E (the BIOS's beep: two
; BELs, one 896 Hz tone twice as long); none runs them all.
; tools/hostchecks/dos16_hostcheck.py runs each part and measures what it played. Ends with 0, or
; the number of the first failed check.
        bits 16
        org 0x100

SB      equ 220h
BUF8    equ 3000h                       ; the 8-bit buffer's segment: linear 30000h, DMA page 3
BUF16   equ 4000h                       ; the 16-bit one: 40000h, page 4
LEN8    equ 4400                        ; 88 whole periods at 22050 Hz, a byte a sample (about 200 ms)
BLK8    equ 2200                        ; an auto-init block: half of it
MPU     equ 330h
FRAMES16 equ 4410                       ; 200 ms of stereo frames, two words each

start:  mov si, 81h
.skip:  lodsb
        cmp al, ' '
        je .skip
        and al, 0DFh
        mov [part], al
        mov ax, 350Fh                   ; IRQ 7 is INT 0Fh
        int 21h
        mov [old_irq], bx
        mov [old_irq + 2], es
        mov dx, irq7
        mov ax, 250Fh
        int 21h
        in al, 21h
        mov [old_mask], al
        and al, 7Fh
        out 21h, al

        mov al, [part]
        cmp al, 'D'
        jne .s
        call dsp_checks
        call opl_detect
        call opl3_check
        jmp finish
.s:     cmp al, 'S'
        jne .p
        call speaker
        jmp finish
.p:     cmp al, 'P'
        jne .w
        call dsp_reset
        call play8
        jmp finish
.w:     cmp al, 'W'
        jne .f
        call dsp_reset
        call play16
        jmp finish
.f:     cmp al, 'F'
        jne .a
        call fm
        jmp finish
.a:     cmp al, 'A'
        jne .b
        call dsp_reset
        call adpcm4
        jmp finish
.b:     cmp al, 'B'
        jne .c
        call dsp_reset
        call adpcm3
        jmp finish
.c:     cmp al, 'C'
        jne .m
        call dsp_reset
        call adpcm2
        jmp finish
.m:     cmp al, 'M'
        jne .i
        call mpu_checks
        call midi_mpu
        jmp finish
.i:     cmp al, 'I'
        jne .e
        call midi_dsp
        jmp finish
.e:     cmp al, 'E'
        jne .all
        call bell
        jmp finish
.all:   mov dx, s_title
        call print
        call dsp_checks
        call mpu_checks
        call opl_detect
        call opl3_check
        mov dx, s_found
        call print
        mov dx, s_speaker
        call print
        call speaker
        mov dx, s_play8
        call print
        call play8
        mov dx, s_play16
        call print
        call play16
        mov dx, s_fm
        call print
        call fm
        mov dx, s_adpcm
        call print
        call dsp_reset
        call adpcm4
        call adpcm3
        call adpcm2
        mov dx, s_midi
        call print
        call midi_mpu
        call midi_dsp
        call bell
finish: call restore
        mov dx, s_ok
        call print
        mov ax, 4C00h
        int 21h

; AL: the failed check. The vector and the mask put back, then the number as the exit code.
fail:   push ax
        call restore
        pop ax
        push ax
        aam                             ; the check's number in two digits
        add ax, 3030h
        mov [s_fail_n], ah
        mov [s_fail_n + 1], al
        mov dx, s_fail
        call print
        pop ax
        mov ah, 4Ch
        int 21h

restore:
        cli
        mov al, [old_mask]
        out 21h, al
        push ds
        lds dx, [old_irq]
        mov ax, 250Fh
        int 21h
        pop ds
        sti
        in al, 61h                      ; the speaker off, whatever happened
        and al, 0FCh
        out 61h, al
        ret

print:  mov ah, 09h
        int 21h
        ret

; --- the DSP ---------------------------------------------------------------------------------

dsp_write:                              ; AL to the DSP, once it is ready
        push ax
        mov dx, SB + 0Ch
.w:     in al, dx
        test al, 80h
        jnz .w
        pop ax
        out dx, al
        ret

dsp_read:                               ; AL from the DSP; CF set when nothing came
        push cx
        mov dx, SB + 0Eh
        mov cx, 0FFFFh
.w:     in al, dx
        test al, 80h
        jnz .got
        loop .w
        pop cx
        stc
        ret
.got:   mov dx, SB + 0Ah
        in al, dx
        pop cx
        clc
        ret

dsp_reset:
        mov dx, SB + 6
        mov al, 1
        out dx, al
        in al, dx                       ; a few microseconds held
        in al, dx
        in al, dx
        in al, dx
        xor al, al
        out dx, al
        call dsp_read
        jc .bad
        cmp al, 0AAh
        jne .bad
        ret
.bad:   mov al, 1
        jmp fail

mixer_read:                             ; AH: the register; AL its value
        mov dx, SB + 4
        mov al, ah
        out dx, al
        inc dx
        in al, dx
        ret

mixer_write:                            ; AH: the register, AL the value
        mov dx, SB + 4
        xchg al, ah
        out dx, al
        xchg al, ah
        inc dx
        out dx, al
        ret

dsp_checks:
        call dsp_reset
        mov al, 0E1h                    ; the version: 4.05
        call dsp_write
        call dsp_read
        cmp al, 4
        mov al, 2
        jne fail
        call dsp_read
        cmp al, 5
        mov al, 2
        jne fail
        mov al, 0E0h                    ; identification: the byte inverted
        call dsp_write
        mov al, 0AAh
        call dsp_write
        call dsp_read
        cmp al, 55h
        mov al, 3
        jne fail
        mov al, 0E4h                    ; the test register, written and read back
        call dsp_write
        mov al, 5Ah
        call dsp_write
        mov al, 0E8h
        call dsp_write
        call dsp_read
        cmp al, 5Ah
        mov al, 4
        jne fail
        mov ah, 80h                     ; the mixer: IRQ 7, DMA 1 and 5
        call mixer_read
        cmp al, 04h
        mov al, 5
        jne fail
        mov ah, 81h
        call mixer_read
        cmp al, 22h
        mov al, 6
        jne fail
        mov ah, 82h                     ; after the reset, no interrupt pending
        call mixer_read
        test al, 03h
        mov al, 7
        jnz fail
        mov ax, 2299h                   ; the SB Pro's master volume, through the SB16's registers
        call mixer_write
        mov ah, 22h
        call mixer_read
        cmp al, 99h
        mov al, 8
        jne fail
        mov ax, 22FFh
        call mixer_write
        mov al, 0E3h                    ; the copyright: "COPYRIGHT (C) ...", ending in 0
        call dsp_write
        call dsp_read
        cmp al, 'C'
        mov al, 9
        jne fail
        mov cx, 60
.copy:  call dsp_read
        jc .short
        test al, al
        jz .blaster
        loop .copy
.short: mov al, 9
        jmp fail
.blaster:                               ; the environment says where the card is
        mov es, [2Ch]
        xor di, di
.var:   cmp byte [es:di], 0
        je .none
        mov si, s_blaster
        mov cx, s_blaster_len
        push di
        repe cmpsb
        pop di
        je .ok
        xor al, al
        mov cx, 0FFFFh
        repne scasb                     ; to the next string
        jmp .var
.none:  mov al, 10
        jmp fail
.ok:    push ds
        pop es
        mov al, 0B4h                    ; ISA time: 1000 reads of the OPL's status on counter 2
        out 43h, al                     ; (mode 2, counting by ones; the speaker stays off)
        xor al, al
        out 42h, al
        out 42h, al
        in al, 61h
        and al, 0FCh
        out 61h, al
        or al, 1                        ; the gate up: it counts from here
        out 61h, al
        call ctr2
        mov si, ax
        mov dx, 388h
        mov cx, 1000
.isa:   in al, dx
        loop .isa
        call ctr2
        sub si, ax                      ; it counts down
        in al, 61h
        and al, 0FCh
        out 61h, al
        cmp si, 1193                    ; at least a millisecond: each read took the bus's microsecond
        mov al, 11
        jb fail
        ret

ctr2:   mov al, 80h                     ; AX: counter 2, latched
        out 43h, al
        in al, 42h
        mov ah, al
        in al, 42h
        xchg al, ah
        ret

; --- the OPL3 --------------------------------------------------------------------------------

opl_write:                              ; AH: the register, AL the value -- with AdLib's waits
        push cx
        mov dx, 388h
        xchg al, ah
        out dx, al
        mov cx, 6
.a:     in al, dx
        loop .a
        inc dx
        mov al, ah
        out dx, al
        dec dx
        mov cx, 35
.d:     in al, dx
        loop .d
        pop cx
        ret

opl_detect:                             ; AdLib's own routine, then the OPL3's status bits
        mov ax, 0460h                   ; both timers masked, then their flags cleared
        call opl_write
        mov ax, 0480h
        call opl_write
        mov dx, 388h
        in al, dx
        mov bl, al
        mov ax, 02FFh                   ; timer 1 one count from its end, started
        call opl_write
        mov ax, 0421h
        call opl_write
        mov dx, 388h
        mov cx, 100                     ; AdLib's 100 reads: 80 microseconds on a bus taking ~1 each
.w:     in al, dx
        loop .w
        mov bh, al
        mov ax, 0460h
        call opl_write
        mov ax, 0480h
        call opl_write
        test bl, 0E0h
        mov al, 20
        jnz fail
        mov al, bh
        and al, 0E0h
        cmp al, 0C0h
        mov al, 21
        jne fail
        mov [opl_status], bh
        ret

opl3_check:                             ; after opl_detect: an OPL2 sets status bits 1 and 2, an OPL3 not
        test byte [opl_status], 06h
        mov al, 22
        jnz fail
        ret

fm:     call opl_detect
        mov ax, 2001h                   ; channel 0's modulator: multiple 1, silent (total level 3Fh)
        call opl_write
        mov ax, 403Fh
        call opl_write
        mov ax, 60F0h
        call opl_write
        mov ax, 800Fh
        call opl_write
        mov ax, 2321h                   ; its carrier: multiple 1, sustained, full level
        call opl_write
        mov ax, 4300h
        call opl_write
        mov ax, 63F0h
        call opl_write
        mov ax, 830Fh
        call opl_write
        mov ax, 0C000h                  ; FM: the carrier alone sounds -- a sine
        call opl_write
        mov ax, 0A044h                  ; F-number 244h in block 4: 440 Hz
        call opl_write
        mov ax, 0B032h                  ; key on
        call opl_write
        mov cx, 9                       ; half a second
        call wait_ticks
        mov ax, 0B012h                  ; key off
        call opl_write
        mov cx, 2
        call wait_ticks
        ret

; --- the PC speaker --------------------------------------------------------------------------

speaker:
        mov al, 0B6h                    ; counter 2, both bytes, mode 3
        out 43h, al
        mov ax, 1193                    ; 1000 Hz
        out 42h, al
        mov al, ah
        out 42h, al
        in al, 61h
        or al, 3
        out 61h, al
        mov cx, 0FFFFh                  ; counter 2's OUT must change in port 61h bit 5
        in al, 61h
        and al, 20h
        mov bl, al
.out:   in al, 61h
        and al, 20h
        cmp al, bl
        jne .moves
        loop .out
        mov al, 30
        jmp fail
.moves: mov cx, 9
        call wait_ticks
        in al, 61h
        and al, 0FCh
        out 61h, al
        mov cx, 2
        call wait_ticks
        ret

bell:   mov dl, 7                       ; BEL twice through DOS: the BIOS beeps on, then longer
        mov ah, 2
        int 21h
        mov ah, 2
        int 21h
        mov cx, 22                      ; 1.2 s: the beep is over by itself
        call wait_ticks
        in al, 61h
        test al, 3
        mov al, 31
        jnz fail
        ret

; --- digital sound through DMA ---------------------------------------------------------------

wait_ticks:                             ; CX timer ticks, halted between interrupts
        push es
        mov ax, 40h
        mov es, ax
        mov bx, [es:6Ch]
.w:     hlt
        mov ax, [es:6Ch]
        sub ax, bx
        cmp ax, cx
        jb .w
        pop es
        ret

wait_irqs:                              ; until BX of the card's interrupts have come; AL fails it after 2 s
        push es
        push ax
        mov ax, 40h
        mov es, ax
        mov cx, [es:6Ch]
.w:     cmp [irqs], bx
        jae .ok
        hlt
        mov ax, [es:6Ch]
        sub ax, cx
        cmp ax, 36
        jb .w
        pop ax
        pop es
        jmp fail
.ok:    pop ax
        pop es
        ret

set_rate:                               ; 41h: 22050 Hz, the high byte first
        mov al, 41h
        call dsp_write
        mov al, 22050 >> 8
        call dsp_write
        mov al, 22050 & 0FFh
        jmp dsp_write

dma1:                                   ; channel 1 at 30000h for LEN8 bytes, mode AL
        mov cx, LEN8
dma1n:                                  ; the same for CX bytes
        push ax
        mov al, 05h                     ; masked while it is set
        out 0Ah, al
        out 0Ch, al                     ; the flip-flop to the low byte
        pop ax
        out 0Bh, al
        xor al, al
        out 02h, al
        out 02h, al
        mov al, 3
        out 83h, al
        mov ax, cx
        dec ax
        out 03h, al
        mov al, ah
        out 03h, al
        mov al, 01h
        out 0Ah, al
        ret

play8:  mov ax, BUF8                    ; 441 Hz: a square wave 50 samples a period
        mov es, ax
        xor di, di
        xor dx, dx
.fill:  mov ax, di
        mov bx, 50
        xor dx, dx
        div bx
        cmp dx, 25
        mov al, 0C0h
        jb .hi
        mov al, 40h
.hi:    stosb
        cmp di, LEN8
        jb .fill
        push ds
        pop es
        mov word [irqs], 0
        call set_rate
        mov al, 49h                     ; single, increment, read from memory, channel 1
        call dma1
        mov al, 14h                     ; a single 8-bit block of LEN8 bytes
        call dsp_write
        mov al, (LEN8 - 1) & 0FFh
        call dsp_write
        mov al, (LEN8 - 1) >> 8
        call dsp_write
        mov bx, 1
        mov al, 40
        call wait_irqs
        in al, 08h                      ; the DMA status: channel 1's terminal count
        test al, 02h
        mov al, 41
        jz fail

        mov al, 59h                     ; auto-init now, both halves 100 ms blocks
        call dma1
        mov al, 0C6h                    ; 8-bit output, auto-init, FIFO
        call dsp_write
        mov al, 00h                     ; mono, unsigned
        call dsp_write
        mov al, (BLK8 - 1) & 0FFh
        call dsp_write
        mov al, (BLK8 - 1) >> 8
        call dsp_write
        mov bx, 2
        mov al, 42
        call wait_irqs
        call dma1_count
        mov si, ax
        mov bx, 3
        mov al, 42
        call wait_irqs
        call dma1_count
        cmp ax, si                      ; the transfer moved on between them
        mov al, 43
        je fail
        mov bx, 5
        mov al, 44
        call wait_irqs
        mov al, 0DAh                    ; end auto-init: one more block, then quiet
        call dsp_write
        mov bx, 6
        mov al, 44
        call wait_irqs
        mov cx, 4
        call wait_ticks
        cmp word [irqs], 6
        mov al, 45
        jne fail
        ret

dma1_count:                             ; AX: channel 1's count now
        out 0Ch, al
        in al, 03h
        mov ah, al
        in al, 03h
        xchg al, ah
        ret

play16: mov ax, BUF16                   ; 882 Hz, both channels: 25 frames a period, +-8000
        mov es, ax
        xor di, di
        xor cx, cx
.fill:  mov ax, cx
        mov bx, 25
        xor dx, dx
        div bx
        mov ax, 8000
        cmp dx, 13
        jb .hi
        neg ax
.hi:    stosw
        stosw
        inc cx
        cmp cx, FRAMES16
        jb .fill
        push ds
        pop es
        mov word [irqs], 0
        call set_rate
        mov al, 05h                     ; channel 5 masked while it is set
        out 0D4h, al
        out 0D8h, al
        mov al, 49h                     ; single, increment, read, channel 5 (1 of the second 8237)
        out 0D6h, al
        xor al, al                      ; the word address: 40000h / 2, its low 16 bits
        out 0C4h, al
        out 0C4h, al
        mov al, 4
        out 8Bh, al
        mov ax, FRAMES16 * 2 - 1        ; words, less one
        out 0C6h, al
        mov al, ah
        out 0C6h, al
        mov al, 01h
        out 0D4h, al
        mov al, 0B0h                    ; 16-bit output, single cycle
        call dsp_write
        mov al, 30h                     ; stereo, signed
        call dsp_write
        mov al, (FRAMES16 * 2 - 1) & 0FFh
        call dsp_write
        mov al, (FRAMES16 * 2 - 1) >> 8
        call dsp_write
        mov bx, 1
        mov al, 50
        call wait_irqs
        mov ah, 82h                     ; acknowledged: no interrupt left pending
        call mixer_read
        test al, 03h
        mov al, 51
        jnz fail
        mov cx, 2
        call wait_ticks
        ret

; --- ADPCM ------------------------------------------------------------------------------------

; BUF8 filled with a reference byte AL, then CX bytes: BL for DX bytes, BH for DX, and again.
adpcm_fill:
        push es
        push ax
        mov ax, BUF8
        mov es, ax
        pop ax
        xor di, di
        stosb
        xor si, si                      ; bytes into this run
.f:     mov al, bl
        stosb
        inc si
        cmp si, dx
        jb .n
        xor si, si
        xchg bl, bh
.n:     loop .f
        pop es
        ret

; Command AL ("with reference") for BX bytes, the reference's included, at 4000 Hz (time constant 6);
; its one interrupt, then the samples of its last byte.
adpcm_play:
        push ax
        mov al, 40h
        call dsp_write
        mov al, 6
        call dsp_write
        mov cx, bx
        mov al, 49h
        call dma1n
        mov word [irqs], 0
        pop ax
        call dsp_write
        mov ax, bx
        dec ax
        call dsp_write
        mov al, ah
        call dsp_write
        mov bx, 1
        mov al, 70
        call wait_irqs
        mov cx, 2
        call wait_ticks
        ret

adpcm4:                                 ; +4 eight times, -4 eight times: a triangle 16 samples long
        mov al, 70h
        mov cx, 1000
        mov bx, 0CC44h
        mov dx, 4
        call adpcm_fill
        mov al, 75h
        mov bx, 1001
        jmp adpcm_play

adpcm3:                                 ; +2 twelve times, -2 twelve times (the third code's 2 bits 01, 11)
        mov al, 74h
        mov cx, 664
        mov bx, 0DB49h
        mov dx, 4
        call adpcm_fill
        mov al, 77h
        mov bx, 665
        jmp adpcm_play

adpcm2:                                 ; five +1s climb to the top step, then +48 +48 -48 -48 around 80h
        mov al, 52h
        mov cx, 500
        mov bx, 5F5Fh
        mov dx, 500
        call adpcm_fill
        push es
        mov ax, BUF8
        mov es, ax
        mov byte [es:1], 55h
        pop es
        mov al, 17h
        mov bx, 501
        jmp adpcm_play

; --- MIDI ------------------------------------------------------------------------------------

mpu_cmd:                                ; AL to the MPU-401's command port, once it takes one
        push ax
        mov dx, MPU + 1
.w:     in al, dx
        test al, 40h
        jnz .w
        pop ax
        out dx, al
        ret

mpu_data:                               ; AL to its data port
        push ax
        mov dx, MPU + 1
.w:     in al, dx
        test al, 40h
        jnz .w
        pop ax
        dec dx
        out dx, al
        ret

mpu_read:                               ; AL from it within CX polls; CF set when nothing came
        mov dx, MPU + 1
.w:     in al, dx
        test al, 80h
        jz .got
        loop .w
        stc
        ret
.got:   dec dx
        in al, dx
        clc
        ret

mpu_ack:                                ; its acknowledgement, or AL fails
        push ax
        mov cx, 1000
        call mpu_read
        jc .bad
        cmp al, 0FEh
        jne .bad
        pop ax
        ret
.bad:   pop ax
        jmp fail

mpu_checks:
        mov al, 0FFh                    ; a reset: acknowledged
        call mpu_cmd
        mov al, 60
        call mpu_ack
        mov al, 0ACh                    ; the version: 1.5
        call mpu_cmd
        mov al, 63
        call mpu_ack
        mov cx, 1000
        call mpu_read
        cmp al, 15h
        mov al, 63
        jne fail
        mov al, 3Fh                     ; UART mode
        call mpu_cmd
        mov al, 64
        call mpu_ack
        mov al, 0FFh                    ; leaves it with no acknowledgement...
        call mpu_cmd
        mov cx, 1000
        call mpu_read
        mov al, 65
        jnc fail
        mov al, 0FFh                    ; ...so the second reset has one
        call mpu_cmd
        mov al, 66
        call mpu_ack
        ret

midi_mpu:
        mov al, 0FFh
        call mpu_cmd
        mov al, 67
        call mpu_ack
        mov al, 3Fh
        call mpu_cmd
        mov al, 67
        call mpu_ack
        mov si, midi_on
        mov cx, midi_on_len
.on:    lodsb
        call mpu_data
        loop .on
        mov cx, 9
        call wait_ticks
        mov si, midi_off
        mov cx, midi_off_len
.off:   lodsb
        call mpu_data
        loop .off
        mov cx, 4                       ; its release rings out
        call wait_ticks
        mov al, 0FFh
        call mpu_cmd
        ret

midi_dsp:                               ; 38h a byte at a time, then the DSP's UART mode for the end
        call dsp_reset
        mov si, midi_dsp_on
        mov cx, midi_dsp_on_len
.on:    mov al, 38h
        call dsp_write
        lodsb
        call dsp_write
        loop .on
        mov cx, 9
        call wait_ticks
        mov al, 34h
        call dsp_write
        mov si, midi_dsp_off
        mov cx, midi_dsp_off_len
.off:   lodsb
        call dsp_write
        loop .off
        mov cx, 4
        call wait_ticks
        call dsp_reset                  ; out of UART mode
        ret

; The card's interrupt: mixer 82h says which, and reading 22Eh or 22Fh acknowledges it.
irq7:   push ax
        push dx
        mov dx, SB + 4
        mov al, 82h
        out dx, al
        inc dx
        in al, dx
        mov ah, al
        test ah, 1
        jz .not8
        mov dx, SB + 0Eh
        in al, dx
.not8:  test ah, 2
        jz .not16
        mov dx, SB + 0Fh
        in al, dx
.not16: inc word [cs:irqs]
        mov al, 20h
        out 20h, al
        pop dx
        pop ax
        iret

part     db 0
old_mask db 0
old_irq  dd 0
irqs     dw 0
opl_status db 0
s_blaster db "BLASTER=A220"
s_blaster_len equ $ - s_blaster
s_title   db "Sound Blaster 16 demo", 13, 10, "$"
s_found   db "Found: DSP 4.05 at 220h (IRQ 7, DMA 1, 5), MPU-401 at 330h, OPL3 at 388h.", 13, 10, "$"
s_speaker db "The PC speaker: 1000 Hz.", 13, 10, "$"
s_play8   db "8-bit sound through DMA: 441 Hz, a block, then auto-init.", 13, 10, "$"
s_play16  db "16-bit stereo through DMA: 882 Hz.", 13, 10, "$"
s_fm      db "The OPL3: A440.", 13, 10, "$"
s_adpcm   db "ADPCM, 4, 2.6 and 2 bits: 250, 167 and 1000 Hz.", 13, 10, "$"
s_midi    db "MIDI, a flute: A440 through the MPU-401, A220 through the DSP.", 13, 10, "$"
; A flute (program 74), A440: an active-sensing byte inside the note-on, which must not break it.
midi_on   db 0C0h, 49h, 90h, 45h, 0FEh, 7Fh
midi_on_len equ $ - midi_on
; Its end by running status: the same note at velocity 0.
midi_off  db 45h, 00h
midi_off_len equ $ - midi_off
midi_dsp_on db 0C0h, 49h, 90h, 39h, 7Fh
midi_dsp_on_len equ $ - midi_dsp_on
midi_dsp_off db 39h, 00h
midi_dsp_off_len equ $ - midi_dsp_off
s_ok      db "SOUND OK", 13, 10, "$"
s_fail    db "SOUND FAILED at check "
s_fail_n  db "00", 13, 10, "$"
