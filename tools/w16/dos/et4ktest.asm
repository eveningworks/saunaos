; et4ktest.asm -- the Tseng ET4000 (userland/utils/w16/et4k16.c), one case a run (dos16_hostcheck.py's
; "et4k" cases, under --video et4000). The tail's first letter picks it:
;   D  the card as VDDSVGA.386 detects it: 3BFh's bit 1 read back as 3D8h's bit 6, the attribute
;      controller's 16h holding a bit, CRTC 33h too, 37h a megabyte; a BIOS mode it has not ignored (text)
;   M  38h, 1024x768: pixels through banks 0 and 5, a read bank apart from the write bank, and the
;      memory unchained -- write mode 1's latch copy and write mode 0's map mask, in bank 2 too -- and
;      INT 33h's range the mode's 1024x768
;   L  38h, one store routine translated while chain-4 is on, then run 2000 times each way: translated
;      code finds the window where the last OUT left it (cpu16.h's live slot)
;   S  38h with CRTC 33h's display start on line 256
;   X  13h on this card: chained, drawn from the same memory
;   P  12h, 16 colours: 3CDh's banks are 64 KiB of each plane, apart from the first, and 33h's display
;      start shows the second -- where WIN386 keeps Windows' screen while a DOS box has the first
; Each run checks what it can itself and ends with the number of the first check that failed (0: all
; passed), leaving its picture for the host check's probes. Under --video vga, D fails its check 1.
        org 100h

start:  mov si, 81h
.skip:  lodsb
        cmp al, ' '
        je .skip
        mov di, cases
.find:  cmp byte [di], 0
        je detect
        cmp al, [di]
        je .go
        add di, 3
        jmp .find
.go:    jmp [di + 1]

fail:   mov ah, 4Ch                     ; AL: the failed check's number
        int 21h
done:   mov ax, 4C00h
        int 21h

; 3CDh: read bank in AH's low 4 bits, write bank in AL's.
banks:  push dx
        shl ah, 4
        or al, ah
        mov dx, 3CDh
        out dx, al
        pop dx
        ret

; Chain-4 off (DL 0) or on (DL 8): the sequencer's memory mode.
chain:  push ax
        push dx
        mov dx, 3C4h
        mov al, 4
        out dx, al
        inc dx
        in al, dx
        and al, 0F7h
        pop dx
        push dx
        or al, dl
        mov dx, 3C5h
        out dx, al
        pop dx
        pop ax
        ret

; The graphics controller's register AH to AL.
gc:     push dx
        xchg al, ah
        mov dx, 3CEh
        out dx, ax
        pop dx
        ret

; The map mask to AL.
mask:   push dx
        mov ah, al
        mov al, 2
        mov dx, 3C4h
        out dx, ax
        pop dx
        ret

set38:  mov ax, 0038h
        int 10h
        mov ah, 0Fh
        int 10h
        cmp al, 38h
        ret

; --- D: detection ----------------------------------------------------------------------------
detect: mov dx, 3BFh                    ; the key's half: 3D8h's bit 6 follows 3BFh's bit 1
        xor al, al
        out dx, al
        mov dx, 3D8h
        in al, dx
        test al, 40h
        mov al, 1
        jnz fail
        mov dx, 3BFh
        mov al, 2
        out dx, al
        mov dx, 3D8h
        in al, dx
        test al, 40h
        mov al, 1
        jz fail
        mov dx, 3BFh
        mov al, 3
        out dx, al
        mov dx, 3D8h
        mov al, 0A0h
        out dx, al
        mov dx, 3DAh                    ; ATC 16h: bit 4 toggled, read back, put back
        in al, dx
        mov dx, 3C0h
        mov al, 36h
        out dx, al
        inc dx
        in al, dx
        mov bl, al
        dec dx
        xor al, 10h
        out dx, al
        mov dx, 3DAh
        in al, dx
        mov dx, 3C0h
        mov al, 36h
        out dx, al
        inc dx
        in al, dx
        xor al, 10h
        cmp al, bl
        mov al, 2
        jne fail
        dec dx
        mov al, bl
        out dx, al
        mov al, 20h
        out dx, al
        mov dx, 3D4h                    ; CRTC 33h keeps what is written
        mov ax, 0233h
        out dx, ax
        mov al, 33h
        out dx, al
        inc dx
        in al, dx
        cmp al, 2
        mov al, 3
        jne fail
        dec dx
        mov ax, 0033h
        out dx, ax
        mov al, 37h                     ; 37h: a megabyte (bit 3, size 3)
        out dx, al
        inc dx
        in al, dx
        and al, 0Bh
        cmp al, 0Bh
        mov al, 4
        jne fail
        mov ax, 0062h                   ; a mode this card has not: nothing changes
        int 10h
        mov ah, 0Fh
        int 10h
        cmp al, 3
        mov al, 5
        jne fail
        jmp done

; --- M: banks and planes -----------------------------------------------------------------------
mbank:  call set38
        mov al, 1
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov byte [es:0], 4              ; (0,0) red, bank 0
        mov ax, 0505h
        call banks
        mov byte [es:1234h], 2          ; bank 5: linear 51234h, (564,324) green
        mov ax, 0202h
        call banks
        mov byte [es:0], 9              ; bank 2's first byte, (0,128) light blue
        mov ax, 0201h                   ; read bank 2, write bank 1
        call banks
        mov al, [es:0]
        cmp al, 9
        mov al, 2
        jne fail
        mov byte [es:10h], 7            ; linear 10010h, (16,64) grey
        mov ax, 0101h
        call banks
        cmp byte [es:10h], 7
        mov al, 3
        jne fail
        xor ax, ax                      ; line 10's first four pixels, chained
        call banks
        mov dword [es:10 * 1024], 04030201h
        xor dl, dl                      ; unchained, write mode 1: read loads the latches, a write copies them
        call chain
        mov al, 0Fh
        call mask
        mov ax, 0501h
        call gc
        mov al, [es:10 * 256]           ; plane offset A00h: line 10's pixels 0-3
        mov [es:11 * 256], al           ; ...onto line 11's
        mov ax, 0500h                   ; write mode 0, planes 0 and 2: pixels 0 and 2 of line 12 white
        call gc
        mov al, 05h
        call mask
        mov byte [es:12 * 256], 0Fh
        mov al, 0Fh                     ; bank 2 unchained: plane offset 20100h, linear 80400h, (0-3,513) yellow
        call mask
        mov ax, 0202h
        call banks
        mov byte [es:100h], 0Eh
        mov dl, 8
        call chain
        xor ax, ax
        call banks
        cmp dword [es:11 * 1024], 04030201h
        mov al, 4
        jne fail
        cmp dword [es:12 * 1024], 000F000Fh
        mov al, 5
        jne fail
        xor ax, ax                      ; INT 33h's range is the mode's pixels: the far corner holds
        int 33h
        mov ax, 4
        mov cx, 1023
        mov dx, 767
        int 33h
        mov ax, 3
        int 33h
        cmp cx, 1023
        mov al, 6
        jne fail
        cmp dx, 767
        mov al, 6
        jne fail
        jmp done

; --- L: the window in a hot loop -------------------------------------------------------------
hot:    call set38
        mov al, 1
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov al, 1
        call mask
        mov cx, 2000                    ; poke translated while the memory is chained: its window closed
        xor bx, bx
.warm:  mov di, bx
        and di, 0FFh
        add di, 2000h
        mov al, 1
        call poke
        inc bx
        loop .warm
        mov cx, 2000                    ; ...then run both ways
        xor bx, bx
.round: mov si, bx
        and si, 0FFh
        xor dl, dl
        call chain
        lea di, [si + 3000h]            ; unchained, plane 0: linear (3000h + i) * 4
        mov al, 0Ch
        call poke
        mov dl, 8
        call chain
        lea di, [si + 2000h]            ; chained: linear 2000h + i
        mov al, 1
        call poke
        inc bx
        loop .round
        mov al, 0Fh
        call mask
        xor si, si
.check: cmp byte [es:2000h + si], 1
        mov al, 2
        jne fail
        mov di, si
        shl di, 2
        cmp dword [es:0C000h + di], 0000000Ch
        mov al, 3
        jne fail
        inc si
        cmp si, 100h
        jb .check
        jmp done

poke:   mov [es:di], al                 ; one store, translated once, run with the window open and closed
        ret

; --- S: the display start's high bits ------------------------------------------------------------
start2: call set38
        mov al, 1
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov ax, 0404h                   ; linear 40000h: line 256's first pixel
        call banks
        mov byte [es:0], 0Eh
        mov dx, 3D4h                    ; the start 10000h dwords: 33h's bit 0, 0Ch and 0Dh 0
        mov ax, 0133h
        out dx, ax
        mov ax, 000Ch
        out dx, ax
        mov ax, 000Dh
        out dx, ax
shown:  mov cx, 2                       ; shown from the next retrace on, as 0Ch and 0Dh are
        mov dx, 3DAh
.out:   in al, dx
        test al, 8
        jnz .out
.in:    in al, dx
        test al, 8
        jz .in
        loop .out
        jmp done

; --- X: 13h -----------------------------------------------------------------------------------------
x13:    mov ax, 0013h
        int 10h
        mov ax, 0A000h
        mov es, ax
        mov byte [es:0], 0Ch            ; (0,0) light red
        mov byte [es:320 * 199 + 319], 0Ah   ; (319,199) light green
        jmp done

; --- P: a 16-colour mode's banks --------------------------------------------------------------------
p12:    mov ax, 0012h
        int 10h
        mov ax, 0A000h
        mov es, ax
        mov al, 0Fh                     ; bank 0: the first 16 pixels white
        call mask
        mov word [es:0], 0FFFFh
        mov ax, 0001h                   ; write bank 1, read bank 0
        call banks
        mov al, 04h
        call mask
        mov byte [es:0], 0F0h           ; bank 1: the first four red, all else clear
        mov byte [es:80 * 479 + 79], 01h        ; and the last
        mov ax, 0204h                   ; read plane 2
        mov dx, 3CEh
        out dx, ax
        cmp byte [es:0], 0FFh           ; bank 0 as it was
        mov al, 1
        jne fail
        mov ax, 0100h                   ; read bank 1, write bank 0
        call banks
        cmp byte [es:0], 0F0h
        mov al, 2
        jne fail
        mov al, 0Fh                     ; the latches from bank 1 written to bank 0
        call mask
        mov ax, 0105h
        mov dx, 3CEh
        out dx, ax
        mov al, [es:0]
        mov [es:1], al
        mov ax, 0005h
        out dx, ax
        xor ax, ax
        call banks
        cmp byte [es:1], 0F0h
        mov al, 3
        jne fail
        mov ax, 0133h                   ; shown from bank 1
        mov dx, 3D4h
        out dx, ax
        jmp shown

cases:  db 'D'
        dw detect
        db 'M'
        dw mbank
        db 'L'
        dw hot
        db 'S'
        dw start2
        db 'X'
        dw x13
        db 'P'
        dw p12
        db 0
