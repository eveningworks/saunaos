; voodoo.com -- THE 3D CARD AS A PROGRAM FINDS IT (userland/utils/w16/voodoo16.c, pci16.c), for
; tools/hostchecks/dos16_hostcheck.py under `--manager nodpmi --3d voodoo`, as 3dfx's Glide drives it:
; whether INT 2Fh 1687h finds a DPMI host (printed); the PCI BIOS's installation check, then the card by
; its IDs (none: "NO CARD", exit 2); BAR0 read through the BIOS and through ports CF8h/CFCh alike, the
; latch read back, a byte of the data port, BAR0 sized and put back; initEnable gating the init
; registers. Then, through FS with a 4 GiB limit (unreal mode, as a raw-switch extender's flat selector
; would): status's free FIFO, fbiInit1 read back, the DAC's answer through fbiInit2 remapped; the back
; buffer filled green with a red square by fastfillCMD; a yellow pixel by a 16-bit LFB store and two by
; a 32-bit one, read back through the LFB, a byte merged into a pixel and a dword across two; a loop of
; register stores into the LFB, translated, read back; an immediate swap (status shows buffer 1); a float written to
; color0 by FSTP and read back, and color0 and stipple written (stipple by FSTP) and read in a loop
; long enough for the JIT; plain writes with no command, then status polled until idle; status's
; retrace bit seen set and clear; two swaps waiting for the retrace, pending until both are done; a fill
; written behind a swap at the retrace waiting for it (status busy), landing in the buffer that is the
; back one once the swap is done, not the one shown; with "h" in the tail, frame after frame written
; and none waited for, the program held a few ahead of the card with the FIFO never full. Then the card's output on -- or, with "off" in the tail, left off so DOS's screen
; shows. Prints "VOODOO OK" and ends with 0, or names the step that failed and ends with 1.
        bits 16
        cpu 486
        org 0x100

%macro say 1
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro
%macro step 1
        mov word [cur], %1
%endmacro
%macro reg_wr 2                         ; register at byte offset %1 := %2, through FS
        mov dword [fs:ebx + %1], %2
%endmacro

FRAMES  equ 40                          ; even: the buffers as they were
LOOPS   equ 4000                        ; past the JIT's threshold many times over
CARD    equ 0058h                       ; bus 0, device 0Bh, function 0: BH:BL as the PCI BIOS gives it
LATCH   equ 80005800h                   ; the same function for CF8h
STATUS  equ 000h
VRETRACE equ 204h
FBZMODE equ 110h
LFBMODE equ 114h
CLIPLR  equ 118h
CLIPY   equ 11Ch
FILL    equ 124h
SWAP    equ 128h
STIPPLE equ 140h
COLOR0  equ 144h
COLOR1  equ 148h
VIDDIM  equ 20Ch
INIT0   equ 210h
INIT1   equ 214h
INIT2   equ 218h
DACDATA equ 22Ch
LFB     equ 400000h

start:  mov ah, 4Ah                     ; 64 KiB for us
        mov bx, 1000h
        int 21h
        mov [rm_far + 2], cs
        xor eax, eax                    ; the code descriptor's base and the table's: this segment's
        mov ax, cs
        shl eax, 4
        mov [gdt + 8 + 2], ax
        shr eax, 16
        mov [gdt + 8 + 4], al
        mov [gdt + 8 + 7], ah
        xor eax, eax
        mov ax, cs
        shl eax, 4
        add eax, gdt
        mov [gdtr + 2], eax

        mov ax, 1687h                   ; a DPMI host, or none (HIMEM alone)
        int 2Fh
        test ax, ax
        jz .host
        say s_nohost
        jmp .bios
.host:  say s_host

.bios:  step s_bios                     ; the PCI BIOS: 2.10, mechanism 1, "PCI "
        mov ax, 0B101h
        int 1Ah
        jc bad
        test ah, ah
        jnz bad
        cmp edx, 20494350h
        jne bad
        mov ax, 0B102h                  ; the card by its IDs
        mov cx, 0001h
        mov dx, 121Ah
        xor si, si
        int 1Ah
        jnc .found
        cmp ah, 86h                     ; "device not found", as a machine without one answers
        jne bad
        say s_nocard
        mov ax, 4C02h
        int 21h
.found: step s_find
        cmp bx, CARD
        jne bad
        mov ax, 0B10Ah                  ; its IDs and BAR0 through the BIOS
        mov bx, CARD
        xor di, di
        int 1Ah
        jc bad
        cmp ecx, 0001121Ah
        jne bad
        mov ax, 0B10Ah
        mov bx, CARD
        mov di, 10h
        int 1Ah
        jc bad
        mov eax, ecx
        and eax, 0FFFFFFF0h
        mov [bar], eax
        test eax, 00FFFFFFh             ; a 16 MB window on a 16 MB boundary, above the first megabyte
        jnz bad
        cmp eax, 1000000h
        jb bad

        step s_ports                    ; the same through configuration mechanism 1
        mov dx, 0CF8h
        mov eax, LATCH + 10h
        out dx, eax
        in eax, dx                      ; the latch reads back
        cmp eax, LATCH + 10h
        jne bad
        mov dx, 0CFCh
        in eax, dx
        and eax, 0FFFFFFF0h
        cmp eax, [bar]
        jne bad
        mov dx, 0CF8h
        mov eax, LATCH
        out dx, eax
        mov dx, 0CFEh                   ; the device ID's low byte, at the data port's third byte
        in al, dx
        cmp al, 01h
        jne bad

        step s_size                     ; BAR0 sized, then put back
        mov dx, 0CF8h
        mov eax, LATCH + 10h
        out dx, eax
        mov dx, 0CFCh
        mov eax, 0FFFFFFFFh
        out dx, eax
        in eax, dx
        cmp eax, 0FF000008h             ; 16 MB, prefetchable
        jne bad
        mov eax, [bar]
        out dx, eax
        in eax, dx
        and eax, 0FFFFFFF0h
        cmp eax, [bar]
        jne bad

        call load_fs                    ; FS 4 GiB, through the program's own descriptor
        mov ebx, [bar]

        step s_status                   ; idle, its FIFO empty
        mov eax, [fs:ebx + STATUS]
        and eax, 3Fh
        cmp eax, 3Fh
        jne bad

        step s_gate                     ; fbiInit1 ignored until initEnable bit 0, then kept
        reg_wr INIT1, 55h
        cmp dword [fs:ebx + INIT1], 0
        jne bad
        mov ecx, 1
        call init_enable
        reg_wr INIT1, 0A0h              ; ten 64-pixel tiles: 640 a row
        reg_wr INIT2, 150 << 11         ; the second buffer 150 pages on: 640 x 480 x 2 bytes
        cmp dword [fs:ebx + INIT1], 0A0h
        jne bad

        step s_dac                      ; the DAC's answer to register 7's 0Bh, read back through fbiInit2
        reg_wr DACDATA, 070Bh
        reg_wr DACDATA, 0D00h
        mov ecx, 5
        call init_enable
        mov eax, [fs:ebx + INIT2]
        cmp eax, 79h
        jne bad
        mov ecx, 1
        call init_enable

        step s_fill                     ; the back buffer green, a red square at 10-19
        reg_wr VIDDIM, (480 << 16) | 639
        reg_wr CLIPLR, 640
        reg_wr CLIPY, 480
        reg_wr FBZMODE, 4200h           ; RGB writes, the back buffer
        reg_wr COLOR1, 00FF00h
        reg_wr FILL, 0
        reg_wr CLIPLR, (10 << 16) | 20
        reg_wr CLIPY, (10 << 16) | 20
        reg_wr COLOR1, 0FF0000h
        reg_wr FILL, 0

        step s_lfb                      ; 5-6-5 into the back buffer, read back from it
        reg_wr LFBMODE, 50h             ; format 0, write and read buffer 1
        mov word [fs:ebx + LFB + (100 * 1024 + 200) * 2], 0FFE0h     ; (200,100) yellow
        mov dword [fs:ebx + LFB + (100 * 1024 + 300) * 2], 07E0F800h ; (300,100) red, (301,100) green
        mov eax, [fs:ebx + LFB + (100 * 1024 + 200) * 2]
        cmp ax, 0FFE0h
        jne bad
        mov eax, [fs:ebx + LFB + (100 * 1024 + 300) * 2]
        cmp eax, 07E0F800h
        jne bad
        mov byte [fs:ebx + LFB + (100 * 1024 + 202) * 2], 1Fh        ; (202,100)'s low byte into its green
        cmp word [fs:ebx + LFB + (100 * 1024 + 202) * 2], 071Fh
        jne bad
        mov dword [fs:ebx + LFB + (100 * 1024 + 401) * 2], 0F800001Fh ; across two dwords: blue, red
        cmp word [fs:ebx + LFB + (100 * 1024 + 401) * 2], 001Fh
        jne bad
        cmp word [fs:ebx + LFB + (100 * 1024 + 402) * 2], 0F800h
        jne bad

        step s_stream                   ; MOV [card], reg in a loop the JIT translates: a dword, then a word
        mov ecx, LOOPS                  ; over its upper half, 512 pixels a row from row 300, each read back
.put:   call pixel_at
        mov [fs:ebx + edi], eax
        not eax
        mov [fs:ebx + edi + 2], ax
        dec ecx
        jnz .put
        mov ecx, LOOPS
.get:   call pixel_at
        mov edx, eax
        not edx
        shl edx, 16
        mov dx, ax
        cmp [fs:ebx + edi], edx
        jne bad
        dec ecx
        jnz .get

        step s_swap                     ; now: buffer 1 shown (as soon as the chip gets to it)
        reg_wr SWAP, 0
        mov ecx, 2000000
.swp:   mov eax, [fs:ebx + STATUS]
        shr eax, 10
        and eax, 3
        cmp eax, 1
        je .swapped
        dec ecx
        jnz .swp
        jmp bad
.swapped:

        step s_x87                      ; a float stored into a register by the FPU, read back
        finit
        fld dword [fval]
        fstp dword [fs:ebx + COLOR0]
        mov eax, [fs:ebx + COLOR0]
        cmp eax, [fval]
        jne bad
        mov ecx, LOOPS                  ; and hot: each store reaches the card, each read answers it
.hot:   mov [fs:ebx + COLOR0], ecx
        cmp [fs:ebx + COLOR0], ecx
        jne bad
        fld dword [fval]
        fstp dword [fs:ebx + STIPPLE]
        mov eax, [fval]
        cmp [fs:ebx + STIPPLE], eax
        jne bad
        dec ecx
        jnz .hot

        step s_idle                     ; plain writes and no command, then status polled: not busy and
        mov ecx, 32                     ;   the memory FIFO empty again (fewer than wake a render thread by
                                        ;   themselves: voodoo16.c's kick() does)
.plain: mov [fs:ebx + COLOR0], ecx
        dec ecx
        jnz .plain
        mov ecx, 2000000
.idle:  mov eax, [fs:ebx + STATUS]
        and eax, 0FFFF380h
        cmp eax, 0FFFF000h
        je .idled
        dec ecx
        jnz .idle
        jmp bad
.idled:

        step s_retrace                  ; status bit 6 seen set, then clear
        mov ecx, 2000000
.set:   test dword [fs:ebx + STATUS], 40h
        jnz .clear
        dec ecx
        jnz .set
        jmp bad
.clear: mov ecx, 2000000
.c2:    test dword [fs:ebx + STATUS], 40h
        jz .vswap
        dec ecx
        jnz .c2
        jmp bad

.vswap: step s_vswap                    ; two swaps at the retrace: both pending, then both done
        reg_wr SWAP, 1
        reg_wr SWAP, 1
        mov byte [fs:4F0h], 1           ; a moment for a snapshot (dos16_check --save-at mark1)
        mov eax, [fs:ebx + STATUS]
        shr eax, 28
        and eax, 7
        cmp eax, 2
        jne bad
        mov ecx, 2000000                ; a third of the way down the frame, status polled (the drawing
.down:  mov eax, [fs:ebx + STATUS]      ;   caught up with): still both, whatever was done early
        cmp dword [fs:ebx + VRETRACE], 160
        ja .third
        dec ecx
        jnz .down
        jmp bad
.third: shr eax, 28
        and eax, 7
        cmp eax, 2
        jne bad
        mov ecx, 2000000
.wait:  mov eax, [fs:ebx + STATUS]
        test eax, 70000000h
        jz .done
        dec ecx
        jnz .wait
        jmp bad
.done:  shr eax, 10                     ; buffer 1 shown again, two swaps on
        and eax, 3
        cmp eax, 1
        jne bad

        step s_queue                    ; a fill behind a swap at the retrace waits for it: busy, then
        reg_wr CLIPLR, (600 << 16) | 610 ;   the fill in the buffer that is the back one after the swap
        reg_wr CLIPY, (400 << 16) | 410
        reg_wr FBZMODE, 4200h
        reg_wr COLOR1, 0000FFh
        reg_wr SWAP, 1
        reg_wr FILL, 0
        mov byte [fs:4F0h], 2           ; a moment for a snapshot: the fill waits (on the CPU thread)
        test dword [fs:ebx + STATUS], 380h
        jz bad
        mov ecx, 2000000
.qwait: test dword [fs:ebx + STATUS], 70000380h
        jz .qdone
        dec ecx
        jnz .qwait
        jmp bad
.qdone: reg_wr LFBMODE, 0               ; buffer 0, now shown: untouched
        cmp word [fs:ebx + LFB + (405 * 1024 + 605) * 2], 0
        jne bad
        reg_wr LFBMODE, 40h             ; buffer 1, the back one: blue
        cmp word [fs:ebx + LFB + (405 * 1024 + 605) * 2], 001Fh
        jne bad
        reg_wr SWAP, 0                  ; buffer 1 shown again for the picture

        mov si, 81h                     ; "h" in the tail: a card on its own thread, whose program is held
.held:  lodsb
        cmp al, 0Dh
        je .shown
        cmp al, 'h'
        jne .held
        step s_ahead                    ; FRAMES frames of a few milliseconds, each a swap at the retrace
        mov bp, FRAMES                  ;   written and never waited for: at no time over 3 waiting, and
.frame: reg_wr SWAP, 1                  ;   the FIFO always said to have room
        reg_wr COLOR1, 0000FFh
        mov ecx, 400000
.work:  dec ecx
        jnz .work
        mov eax, [fs:ebx + STATUS]
        mov edx, eax
        shr edx, 28
        and dl, 7
        cmp dl, 3
        ja bad
        shr eax, 12
        cmp ax, 0FFFFh
        jne bad
        dec bp
        jnz .frame

.shown: mov si, 81h                     ; "off" in the tail: DOS's screen stays
.tail:  lodsb
        cmp al, 0Dh
        je .on
        cmp al, 'o'
        je .off
        jmp .tail
.on:    reg_wr INIT0, 1                 ; the card's output on the monitor
.off:   say s_ok
        mov ax, 4C00h
        int 21h

; ECX, 1 to LOOPS -> EDI its pixel pair's offset in the window, EAX its value.
pixel_at:
        mov edi, ecx
        shr edi, 8
        shl edi, 11
        movzx eax, cl
        lea edi, [edi + eax * 4 + LFB + (300 * 1024) * 2]
        imul eax, ecx, 0A35Bh
        ret

bad:    mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; initEnable (configuration register 40h) := ECX, through the PCI BIOS.
init_enable:
        push ebx
        mov ax, 0B10Dh
        mov bx, CARD
        mov di, 40h
        int 1Ah
        pop ebx
        ret

; FS from the program's own GDT, 4 GiB: into protected mode, the load, and out again, the limit kept.
load_fs:
        pushf
        cli
        lgdt [gdtr]
        mov eax, cr0
        or al, 1
        mov cr0, eax
        jmp 08h:.pm
.pm:    mov bx, 10h
        mov fs, bx
        mov eax, cr0
        and al, 0FEh
        mov cr0, eax
        jmp far [rm_far]
.rm:    popf
        ret

        align 8
gdt:    dq 0
        dw 0FFFFh, 0, 9A00h, 0          ; 08h: this code, 64 KiB (its base filled in)
        dw 0FFFFh, 0, 9200h, 008Fh      ; 10h: data, base 0, 4 GiB
gdt_end:
gdtr:   dw gdt_end - gdt - 1
        dd 0
rm_far: dw load_fs.rm, 0
bar     dd 0
fval    dd 3.25
cur     dw 0
s_ok     db "VOODOO OK", 13, 10, "$"
s_host   db "DPMI HOST", 13, 10, "$"
s_nohost db "NO DPMI HOST", 13, 10, "$"
s_nocard db "NO CARD", 13, 10, "$"
s_bios   db "VOODOO: the PCI BIOS", 13, 10, "$"
s_find   db "VOODOO: the card's function and IDs", 13, 10, "$"
s_ports  db "VOODOO: configuration through CF8h", 13, 10, "$"
s_size   db "VOODOO: BAR0 sized", 13, 10, "$"
s_status db "VOODOO: status", 13, 10, "$"
s_gate   db "VOODOO: initEnable and fbiInit1", 13, 10, "$"
s_dac    db "VOODOO: the DAC", 13, 10, "$"
s_fill   db "VOODOO: fastfill", 13, 10, "$"
s_lfb    db "VOODOO: the LFB", 13, 10, "$"
s_stream db "VOODOO: stores streamed into the LFB", 13, 10, "$"
s_swap   db "VOODOO: swap", 13, 10, "$"
s_x87    db "VOODOO: FSTP into a register", 13, 10, "$"
s_idle  db "VOODOO: idle after plain writes", 13, 10, "$"
s_retrace db "VOODOO: the retrace", 13, 10, "$"
s_vswap  db "VOODOO: swaps at the retrace", 13, 10, "$"
s_ahead  db "VOODOO: frames never waited for", 13, 10, "$"
s_queue  db "VOODOO: a fill queued behind a swap", 13, 10, "$"
