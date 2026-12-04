; dpmidemo.asm -- a 32-bit DOS program in w16's DOS window (docs/design/dos-design.md, stage 4):
; DPMI's switch to protected mode, a flat 4 GiB code and data selector made with INT 31h, and 32-bit
; code that unchains mode 13h into mode X and fills it -- all four planes at once -- with 16 bands of
; colour by ordinary MOV stores, which the JIT translates and sends through the VGA's latches. A key,
; then back to text: "DPMI demo done." Run: w16 /usr/share/w16/dos/dpmidemo.com
        bits 16
        org 100h

        mov [rmseg], cs
        mov ah, 4Ah                     ; 64 KiB for us, the rest for the host's data
        mov bx, 1000h
        int 21h
        mov ax, 1687h                   ; a DPMI host?
        int 2Fh
        test ax, ax
        jnz no_dpmi
        mov [entry], di
        mov [entry + 2], es
        mov bx, si
        mov ah, 48h
        int 21h
        jc no_dpmi
        mov es, ax
        mov ax, 1                       ; a 32-bit client
        call far [entry]
        jc no_dpmi

        ; Protected mode, CS and DS selectors of this segment. Two descriptors, flat 4 GiB:
        ; code (32-bit) and data.
        xor ax, ax
        mov cx, 2
        int 31h
        jc fail
        mov [code32 + 4], ax
        mov bx, ax
        mov cx, 0FAh | 0C000h           ; present, ring 3, code; granular, 32-bit
        call flat
        add bx, 8
        mov [flatds], bx
        mov cx, 0F2h | 0C000h           ; data
        call flat
        movzx ebx, word [rmseg]         ; this segment's linear address: the 32-bit code finds itself by it
        shl ebx, 4
        lea eax, [ebx + start32]
        mov [code32], eax
        mov ax, [flatds]
        jmp dword far [code32]

flat:                                   ; BX: base 0, limit 4 GiB, access CX
        push cx
        xor cx, cx
        xor dx, dx
        mov ax, 7
        int 31h
        mov cx, 0FFFFh
        mov dx, 0FFFFh
        mov ax, 8
        int 31h
        pop cx
        mov ax, 9
        int 31h
        ret

no_dpmi:
        mov dx, m_nodpmi
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

fail:
        mov ax, 4C02h
        int 21h

m_nodpmi db "No DPMI host.", 13, 10, "$"
rmseg    dw 0
flatds   dw 0
entry    dd 0
code32   dd 0
         dw 0

        bits 32
start32:                                ; flat CS, AX the flat data selector, EBX our linear address
        mov ds, ax
        mov es, ax
        mov ax, 0013h                   ; mode 13h, through the BIOS in real mode
        int 10h
        mov dx, 3C4h                    ; unchained: mode X, its four planes behind the latches
        mov ax, 0604h                   ; the sequencer's memory mode: chain-4 off
        out dx, ax
        mov ax, 0F02h                   ; the map mask: every plane at once
        out dx, ax
        mov dx, 3D4h
        mov ax, 0014h                   ; the CRTC's underline: no doubleword mode
        out dx, ax
        mov ax, 0E317h                  ; its mode control: byte mode
        out dx, ax
        mov edi, 0A0000h
        xor esi, esi                    ; the row
.row:   mov eax, esi                    ; its band: 16 of them, 12 or 13 rows each
        shl eax, 4
        xor edx, edx
        mov ecx, 200
        div ecx
        add al, 20h                     ; colours 20h-2Fh: the default palette's hue circle
        mov ah, al
        mov edx, eax
        shl eax, 16
        mov ax, dx
        mov ecx, 20                     ; 80 bytes a row, a dword at a time
.dw:    mov [edi], eax
        add edi, 4
        dec ecx
        jnz .dw
        inc esi
        cmp esi, 200
        jb .row
        xor ah, ah                      ; a key
        int 16h
        mov ax, 0003h
        int 10h
        lea esi, [ebx + m_done]
.say:   mov dl, [esi]                   ; INT 21h 02h, reflected: a character at a time
        test dl, dl
        jz .end
        mov ah, 2
        int 21h
        inc esi
        jmp .say
.end:   mov ax, 4C00h
        int 21h

m_done   db "DPMI demo done.", 13, 10, 0
