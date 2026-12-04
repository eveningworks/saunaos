; vbelfb.asm -- VESA from protected mode (userland/utils/w16/vbe16.c, dosdpmi16.c's 0800h), as a
; DOS-extended game uses it, for dos16_hostcheck.py's "vbelfb" cases. In real mode it sets the mode
; with the linear-buffer bit, reads the mode's PhysBasePtr, and copies 4F0Ah's protected-mode table
; into its own segment; then it switches as a 32-bit DPMI client, maps the frame buffer with 0800h,
; makes a selector over it and a 32-bit code alias of itself, and calls the copied code through a
; 32-bit thunk, as a program does. The tail picks the case:
;   D  141h (640x480, 32 bits): pixels through the frame buffer; the PM interface's display start
;      moved one line down, so (10,1) shows at (10,0); its bank switched to 1 and a pixel written at
;      A000 read back through the frame buffer (the bank and the buffer are one memory), shown at
;      (384,24)
;   P  101h (640x480, 256 colours): the PM interface's palette sets colour 7, drawn at (0,0)
; Ends with 0, or the number of the step that failed.
        bits 16
        org 100h

RS_EDX equ 0x14

start:  mov [rmseg], cs
        mov ah, 4Ah                     ; 64 KiB for us, the rest for the host's data
        mov bx, 1000h
        int 21h
        mov si, 81h
.skip:  lodsb
        cmp al, ' '
        je .skip
        mov [kind], al
        mov word [mode], 4141h
        cmp al, 'P'
        jne .set
        mov word [mode], 4101h
.set:   push cs                         ; the mode's block: PhysBasePtr
        pop es
        mov cx, [mode]
        and cx, 1FFh
        mov di, buf
        mov ax, 4F01h
        int 10h
        cmp ax, 004Fh
        mov al, 1
        jne fail
        mov eax, [buf + 28h]
        mov [phys], eax
        test eax, eax
        mov al, 2
        jz fail
        mov bx, [mode]
        mov ax, 4F02h
        int 10h
        cmp ax, 004Fh
        mov al, 3
        jne fail
        mov ax, 4F0Ah                   ; the PM interface, copied in
        xor bx, bx
        int 10h
        cmp ax, 004Fh
        mov al, 4
        jne fail
        cmp cx, 256
        mov al, 5
        ja fail
        push ds
        push es
        pop ds
        pop es
        mov si, di
        mov di, pmtab
        rep movsb
        push cs
        pop ds

; --- the switch ----------------------------------------------------------------------------
        mov ax, 1687h
        int 2Fh
        test ax, ax
        mov al, 6
        jnz fail
        mov [entry], di
        mov [entry + 2], es
        mov bx, si
        mov ah, 48h
        int 21h
        mov al, 7
        jc fail
        mov es, ax
        mov ax, 1                       ; a 32-bit client
        call far [entry]
        mov al, 8
        jc fail

; --- protected mode --------------------------------------------------------------------------
        mov ax, ds
        mov es, ax
        mov bx, [phys + 2]              ; 0800h: the frame buffer's 8 MB
        mov cx, [phys]
        mov si, 80h
        xor di, di
        mov ax, 0800h
        int 31h
        mov al, 10
        jc fail
        mov [lin], cx
        mov [lin + 2], bx
        mov eax, [lin]                  ; an identity map: what came back is where it is
        cmp eax, [phys]
        mov al, 11
        jne fail
        call newsel                     ; a data selector over it
        mov [fbsel], ax
        mov bx, ax
        mov cx, [lin]
        mov dx, cx
        mov cx, [lin + 2]
        mov ax, 7
        int 31h
        mov al, 12
        jc fail
        mov bx, [fbsel]
        mov cx, 007Fh
        mov dx, 0FFFFh
        mov ax, 8
        int 31h
        mov al, 13
        jc fail
        call newsel                     ; a 32-bit code alias of this segment
        mov [csel32], ax
        mov bx, ax
        movzx edx, word [rmseg]
        shl edx, 4
        mov cx, dx
        shr edx, 16
        xchg cx, dx
        mov ax, 7
        int 31h
        mov bx, [csel32]
        xor cx, cx
        mov dx, 0FFFFh
        mov ax, 8
        int 31h
        mov bx, [csel32]
        mov cx, 40FAh                   ; present, ring 3, code, readable; 32-bit
        mov ax, 9
        int 31h
        mov al, 14
        jc fail
        mov ax, [csel32]
        mov [thunkp + 4], ax
        mov fs, [fbsel]
        cmp byte [kind], 'P'
        je pal

; --- D: 32 bits ------------------------------------------------------------------------------
        mov dword [fs:40], 00123456h    ; (10,0), shown until the start moves
        mov dword [fs:2560 + 40], 00654321h   ; (10,1)
        xor bx, bx                      ; PM: the start one line on, 2560 bytes = 640 dwords
        mov cx, 640
        xor dx, dx
        mov ax, [pmtab + 2]
        call pmcall
        xor bx, bx                      ; PM: bank 1
        mov dx, 1
        mov ax, [pmtab]
        call pmcall
        mov ax, 2                       ; A000's selector
        mov bx, 0A000h
        int 31h
        mov cx, ax
        mov al, 15
        jc fail
        mov gs, cx
        mov dword [gs:0], 00ABCDEFh     ; video memory's 65536: (384,25), at (384,24) once shown
        mov esi, 65536
        cmp dword [fs:esi], 00ABCDEFh
        mov al, 16
        jne fail
        jmp done

; --- P: the palette --------------------------------------------------------------------------
pal:    mov ecx, 1                      ; PM: colour 7 red, ES:EDI the entry
        mov edx, 7
        mov edi, pal7
        mov ax, [pmtab + 4]
        call pmcall
        mov byte [fs:0], 7
        jmp done

; A selector of our own, in AX.
newsel: xor ax, ax
        mov cx, 1
        int 31h
        jc .bad
        ret
.bad:   mov al, 9
        jmp fail

; The PM interface's routine at table offset AX, through the 32-bit thunk.
pmcall: push eax
        movzx eax, ax
        add eax, pmtab
        mov [target], eax
        pop eax
        mov eax, [target]
        db 66h                          ; o32: the far call pushes CS:EIP for the thunk's 32-bit RETF
        call far [thunkp]
        ret

fail:   mov ah, 4Ch
        int 21h
done:   mov ax, 4C00h
        int 21h

        bits 32
thunk:  call eax                        ; the copied code, called near as the interface asks
        retf
        bits 16

align 4
phys    dd 0
lin     dd 0
entry   dd 0
target  dd 0
thunkp  dd thunk
        dw 0
rmseg   dw 0
mode    dw 0
fbsel   dw 0
csel32  dw 0
kind    db 0
pal7    db 0, 0, 63, 0                  ; blue, green, red, 0
buf     times 256 db 0
pmtab   times 256 db 0
