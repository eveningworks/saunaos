; vbetest.asm -- the VESA BIOS Extensions in real mode (userland/utils/w16/vbe16.c), one case a run
; (dos16_hostcheck.py's "vbe" cases). The tail's first letter picks it:
;   I  4F00h's controller block and 4F01h's mode blocks, an unknown mode and function refused (text)
;   B  101h through the 64 KiB bank: pixels in banks 0, 1 and 4, 4F09h's palette, the BIOS's pixel
;   S  101h with 4F06h's 1024-byte lines and 4F07h's display start on line 480
;   F  101h, the bank switched by a far call to 4F01h's WinFuncPtr
;   D  111h, then the CRTC's double scan and 401 lines, as Screamer 2 sets them: 200 rows
;   T  10Eh, 320x200, whose rows the mode itself doubles;  G  105h, whose 768 lines need the CRTC's bit 9
;   H  111h, 16 bits a pixel;  R  112h, 24;  W  141h, 32
;   8  101h with 4F08h's 8-bit DAC
;   P  102h, VESA's planar 800x600, through the BIOS's pixels
;   L  4F02h's linear-buffer bit kept by 4F03h; refused for the planar mode
; Each run checks what it can itself and ends with the number of the first check that failed (0:
; all passed), leaving its picture for the host check's probes.
        org 100h

%macro vbe 1                            ; INT 10h 4Fxxh, and AX must come back 004Fh
        mov ax, 4F00h | %1
        int 10h
        cmp ax, 004Fh
%endmacro

start:  mov si, 81h
.skip:  lodsb
        cmp al, ' '
        je .skip
        mov di, cases
.find:  cmp byte [di], 0
        je info
        cmp al, [di]
        je .go
        add di, 3
        jmp .find
.go:    jmp [di + 1]

fail:   mov ah, 4Ch                     ; AL: the failed check's number
        int 21h
done:   mov ax, 4C00h
        int 21h

; 4F05h: bank DX of window A.
bank:   push ax
        push bx
        xor bx, bx
        vbe 05h
        pop bx
        pop ax
        ret

; --- I: the blocks ---------------------------------------------------------------------------
info:   push cs
        pop es
        mov dword [buf], "VBE2"
        mov di, buf
        vbe 00h
        mov al, 1
        jne fail
        cmp dword [buf], "VESA"
        mov al, 2
        jne fail
        cmp word [buf + 4], 0200h
        mov al, 3
        jne fail
        cmp word [buf + 12h], 128       ; 8 MB in 64 KiB blocks
        mov al, 4
        jne fail
        les bx, [buf + 6]               ; the OEM name
        cmp byte [es:bx], 'S'
        mov al, 5
        jne fail
        les bx, [buf + 0Eh]             ; the mode list: 26 modes, 112h among them, then FFFFh
        xor cx, cx
        xor dx, dx
.mode:  mov ax, [es:bx]
        cmp ax, 0FFFFh
        je .listed
        cmp ax, 0112h
        jne .next
        inc dx
.next:  inc cx
        add bx, 2
        cmp cx, 100
        jb .mode
.listed: cmp cx, 26
        mov al, 6
        jne fail
        cmp dx, 1
        mov al, 7
        jne fail
        cmp dword [buf + 16h], 0        ; VBE 2.0's vendor name, asked for with "VBE2"
        mov al, 8
        je fail
        push cs
        pop es
        mov cx, 0101h
        mov di, buf
        vbe 01h
        mov al, 9
        jne fail
        test word [buf], 81h            ; supported, a linear frame buffer
        mov al, 10
        jz fail
        cmp word [buf + 4], 64          ; 64 KiB granularity
        mov al, 11
        jne fail
        cmp word [buf + 10h], 640       ; bytes a line
        mov al, 12
        jne fail
        cmp word [buf + 12h], 640
        mov al, 13
        jne fail
        cmp word [buf + 14h], 480
        mov al, 14
        jne fail
        cmp byte [buf + 19h], 8         ; 8 bits a pixel, packed
        mov al, 15
        jne fail
        cmp byte [buf + 1Bh], 4
        mov al, 15
        jne fail
        cmp dword [buf + 28h], 0        ; PhysBasePtr
        mov al, 16
        je fail
        mov cx, 0111h
        mov di, buf
        vbe 01h
        mov al, 17
        jne fail
        cmp byte [buf + 1Bh], 6         ; direct colour, red 5 bits at 11, green 6 at 5, blue 5 at 0
        mov al, 18
        jne fail
        cmp dword [buf + 1Fh], 05060B05h
        mov al, 19
        jne fail
        cmp word [buf + 23h], 0005h
        mov al, 20
        jne fail
        mov cx, 01FFh                   ; no such mode
        mov di, buf
        mov ax, 4F01h
        int 10h
        cmp ax, 014Fh
        mov al, 21
        jne fail
        mov ax, 4F0Bh                   ; no such function
        int 10h
        cmp ax, 014Fh
        mov al, 22
        jne fail
        jmp done

; --- B: banks, the palette, the BIOS's pixel ----------------------------------------------------
banks:  mov bx, 0101h
        vbe 02h
        mov al, 1
        jne fail
        push cs
        pop es
        mov di, pal3
        xor bx, bx                      ; 1-3: red, green, blue
        mov cx, 3
        mov dx, 1
        vbe 09h
        mov al, 2
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov byte [es:0], 1              ; (0,0)
        mov dx, 1
        call bank
        mov al, 3
        jne fail
        mov byte [es:0], 2              ; linear 65536: (256,102)
        mov dx, 4
        call bank
        mov byte [es:0AFFFh], 3         ; linear 307199: (639,479)
        mov ax, 4F05h                   ; the bank read back
        mov bx, 0100h
        int 10h
        cmp dx, 4
        mov al, 4
        jne fail
        mov dx, 1                       ; bank 1 again holds what was written there
        call bank
        cmp byte [es:0], 2
        mov al, 5
        jne fail
        mov ax, 0C01h                   ; the BIOS's pixel: (10,10) colour 1, and read back
        xor bx, bx
        mov cx, 10
        mov dx, 10
        int 10h
        mov ah, 0Dh
        int 10h
        cmp al, 1
        mov al, 6
        jne fail
        jmp done

; --- S: the scan line and the display start ---------------------------------------------------
scroll: mov bx, 0101h
        vbe 02h
        mov al, 1
        jne fail
        xor bx, bx                      ; 1024 pixels a line
        mov cx, 1024
        vbe 06h
        mov al, 2
        jne fail
        cmp bx, 1024
        mov al, 3
        jne fail
        cmp dx, 480
        mov al, 4
        jb fail
        mov ax, 0A000h                  ; line 480 starts at 491520: bank 7, 8000h
        mov es, ax
        mov dx, 7
        call bank
        mov byte [es:8000h], 1
        xor bx, bx                      ; the picture starts there
        xor cx, cx
        mov dx, 480
        vbe 07h
        mov al, 5
        jne fail
        mov bx, 1
        vbe 07h
        mov al, 6
        jne fail
        cmp dx, 480
        mov al, 7
        jne fail
        test cx, cx
        mov al, 8
        jne fail
        jmp done

; --- F: the bank through WinFuncPtr ----------------------------------------------------------
winfn:  push cs
        pop es
        mov cx, 0101h
        mov di, buf
        vbe 01h
        mov al, 1
        jne fail
        mov bx, 0101h
        vbe 02h
        mov al, 2
        jne fail
        xor bx, bx
        mov dx, 2
        call far [buf + 0Ch]
        mov ax, 0A000h                  ; linear 131072: (512,204)
        mov es, ax
        mov byte [es:0], 1
        mov ax, 4F05h
        mov bx, 0100h
        int 10h
        cmp dx, 2
        mov al, 3
        jne fail
        jmp done

; --- H, R, W: direct colour ------------------------------------------------------------------
hi16:   mov bx, 0111h
        vbe 02h
        mov al, 1
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov word [es:0], 0F800h         ; red, green, blue
        mov word [es:2], 07E0h
        mov word [es:4], 001Fh
        jmp done

true24: mov bx, 0112h
        vbe 02h
        mov al, 1
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov word [es:0], 2233h          ; (0,0) 112233h
        mov byte [es:2], 11h
        jmp done

true32: mov bx, 0141h
        vbe 02h
        mov al, 1
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov dword [es:4], 00ABCDEFh     ; (1,0)
        jmp done

; --- D, T, G: the rows the CRTC shows -------------------------------------------------------------
%macro crtc 2
        mov ax, %2 << 8 | %1
        out dx, ax
%endmacro

double: mov bx, 0111h
        vbe 02h
        mov al, 1
        jne fail
        mov dx, 3D4h
        crtc 11h, 0Eh                   ; registers 0 to 7 writable
        crtc 09h, 80h                   ; each line twice
        crtc 12h, 90h                   ; the display ends after line 190h
        crtc 07h, 1Fh
        mov dx, 3                       ; row 199, at 199 * 1280: bank 3, offset 0E300h
        call bank
        mov ax, 0A000h
        mov es, ax
        mov word [es:0E300h], 0F800h
        jmp done

low16:  mov bx, 010Eh
        vbe 02h
        mov al, 1
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov word [es:0], 07E0h
        jmp done

tall:   mov bx, 0105h
        vbe 02h
        mov al, 1
        jne fail
        mov dx, 11                      ; row 767, at 767 * 1024: bank 11, offset 0FC00h
        call bank
        mov ax, 0A000h
        mov es, ax
        mov byte [es:0FC00h], 4
        jmp done

; --- 8: the DAC's eight bits --------------------------------------------------------------------
dac8:   mov bx, 0101h
        vbe 02h
        mov al, 1
        jne fail
        mov bx, 0800h
        vbe 08h
        mov al, 2
        jne fail
        cmp bh, 8
        mov al, 3
        jne fail
        push cs
        pop es
        mov di, pal8
        xor bx, bx
        mov cx, 1
        mov dx, 5
        vbe 09h
        mov al, 4
        jne fail
        mov ax, 0A000h
        mov es, ax
        mov byte [es:0], 5              ; (0,0) 804020h, not its low six bits
        jmp done

; --- P: 102h, the planar 800x600 ---------------------------------------------------------------
planar: mov bx, 0102h
        vbe 02h
        mov al, 1
        jne fail
        vbe 03h
        mov al, 2
        jne fail
        cmp bx, 0102h
        mov al, 3
        jne fail
        mov ax, 0C0Eh                   ; (799,599) yellow, (0,0) red
        xor bx, bx
        mov cx, 799
        mov dx, 599
        int 10h
        mov ax, 0C04h
        xor cx, cx
        xor dx, dx
        int 10h
        jmp done

; --- L: the linear buffer's bit ----------------------------------------------------------------
linear: mov bx, 4101h
        vbe 02h
        mov al, 1
        jne fail
        vbe 03h
        cmp bx, 4101h
        mov al, 2
        jne fail
        mov ax, 4F02h                   ; planar has no linear buffer
        mov bx, 4102h
        int 10h
        cmp ax, 014Fh
        mov al, 3
        jne fail
        jmp done

cases:  db 'I'
        dw info
        db 'B'
        dw banks
        db 'S'
        dw scroll
        db 'F'
        dw winfn
        db 'D'
        dw double
        db 'T'
        dw low16
        db 'G'
        dw tall
        db 'H'
        dw hi16
        db 'R'
        dw true24
        db 'W'
        dw true32
        db '8'
        dw dac8
        db 'P'
        dw planar
        db 'L'
        dw linear
        db 0

pal3:   db 0, 0, 63, 0,   0, 63, 0, 0,   63, 0, 0, 0     ; blue, green, red, 0: red, green, blue
pal8:   db 20h, 40h, 80h, 0
buf:    times 512 db 0
