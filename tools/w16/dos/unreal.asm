; unreal.com -- UNREAL MODE, a program's own switch to protected mode and back (cpu16.c's gpm, cpu16.h),
; for tools/hostchecks/dos16_hostcheck.py under `--manager himem`, as Ultima VII's memory manager runs:
; an XMS block above 1 MB, locked for its address; LGDT, MOV CR0 and a far jump into its own code
; descriptor; FS loaded with a 4 GiB limit; PE cleared again. Then in real mode: a dword written
; through FS at the block's address, read back by XMS's own move (another path to the same bytes);
; FS reloaded with a paragraph many times, its limit kept -- in a loop long enough for the JIT to
; translate; GS with a 2 MB limit, between 64 KiB and the arena (the JIT's mixed case); SGDT giving
; back what LGDT loaded; XMS 04h (A20 off) answered done. Then FS's limit back to 64 KiB (through LMSW)
; and a hot, translated loop whose last read is past 64 KiB: #GP, INT 0Dh as a 386 raises it in real
; mode, whose handler here makes FS 4 GiB again and returns to the read -- once, not never and not twice.
; Then an opcode no processor since the first 386 has (XBTS, by which WIN.COM knows one): INT 6, to the
; program's own handler with IP at the opcode, which steps over it.
; Prints "UNREAL OK" and ends with 0, or names the step that failed and ends with 1.
        bits 16
        cpu 386
        org 0x100

%macro say 1
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro
%macro step 1
        mov word [cur], %1
%endmacro

LOOPS   equ 4000                        ; past the JIT's threshold many times over

start:  mov ah, 4Ah                     ; 64 KiB for us
        mov bx, 1000h
        int 21h
        mov [rm_far + 2], cs
        mov [mvseg], cs
        xor eax, eax                    ; the code descriptor's base and the tables': this segment's
        mov ax, cs
        shl eax, 4
        mov [cs_lin], eax
        mov [gdt + 8 + 2], ax
        shr eax, 16
        mov [gdt + 8 + 4], al
        mov [gdt + 8 + 7], ah
        mov eax, [cs_lin]
        add eax, gdt
        mov [gdtr + 2], eax

        step s_real                     ; bare real mode: PE clear, as HIMEM alone leaves it
        smsw ax
        test al, 1
        jnz bad

        step s_xms                      ; 64 KiB of XMS, locked for its linear address
        mov ax, 4300h
        int 2Fh
        cmp al, 80h
        jne bad
        mov ax, 4310h
        int 2Fh
        mov [xms], bx
        mov [xms + 2], es
        push cs
        pop es
        mov ah, 09h
        mov dx, 64
        call far [xms]
        cmp ax, 1
        jne bad
        mov [hnd], dx
        mov ah, 0Ch
        call far [xms]
        cmp ax, 1
        jne bad
        mov [lin], bx
        mov [lin + 2], dx
        cmp dword [lin], 100000h        ; above 1 MB, or this proves nothing
        jb bad
        step s_a20                      ; A20 "off": answered done, as Voodoo's exit needs
        mov ah, 04h
        call far [xms]
        cmp ax, 1
        jne bad

        step s_enter                    ; FS 4 GiB, through the program's own descriptor
        mov bx, 10h
        call load_fs
        step s_sgdt
        sgdt [tmp6]
        mov ax, [tmp6]
        cmp ax, [gdtr]
        jne bad
        mov eax, [tmp6 + 2]
        cmp eax, [gdtr + 2]
        jne bad

        step s_write                    ; above 1 MB through FS, read back through XMS's move
        mov ebx, [lin]
        mov dword [fs:ebx], 55AA1234h
        mov dword [fs:ebx + 0FFFCh], 0BADCAFEh
        mov ah, 0Bh
        mov si, mv
        call far [xms]
        cmp ax, 1
        jne bad
        cmp dword [buf], 55AA1234h
        jne bad

        step s_kept                     ; a paragraph loaded into FS keeps its 4 GiB limit; the edge
        call read_loop                  ; loop made hot here, with that reach, for the INT 0Dh step
        jc bad
        call edge_loop
        jc bad

        step s_mixed                    ; GS's limit 2 MB: neither 64 KiB nor past the arena
        mov bx, 20h
        call load_gs
        mov ebx, [lin]
        mov cx, LOOPS
.gs:    xor ax, ax
        mov gs, ax
        cmp dword [gs:ebx + 0FFFCh], 0BADCAFEh
        jne bad
        dec cx
        jnz .gs

        step s_int0d                    ; FS 64 KiB again: the loop's first read is INT 0Dh, once
        push es
        xor ax, ax
        mov es, ax
        mov eax, [es:0Dh * 4]
        mov [old0d], eax
        mov word [es:0Dh * 4], gp_handler
        mov [es:0Dh * 4 + 2], cs
        pop es
        mov bx, 18h
        call load_fs_lmsw
        mov word [gps], 0
        call edge_loop
        pushf
        push es
        xor ax, ax
        mov es, ax
        mov eax, [old0d]
        mov [es:0Dh * 4], eax
        pop es
        popf
        jc bad
        cmp word [gps], 1
        jne bad

        step s_int6                     ; XBTS: INT 6 at the opcode, once
        push es
        xor ax, ax
        mov es, ax
        mov eax, [es:6 * 4]
        mov [old6], eax
        mov word [es:6 * 4], ud_handler
        mov [es:6 * 4 + 2], cs
        mov word [uds], 0
        mov bx, 1234h
        mov dx, sp
.ud:    db 0Fh, 0A6h, 0C0h              ; xbts ax, ax
        mov cx, sp
        mov eax, [old6]
        mov [es:6 * 4], eax
        pop es
        cmp cx, dx
        jne bad
        cmp bx, 1234h
        jne bad
        cmp word [uds], 1
        jne bad
        cmp word [udip], .ud
        jne bad

        mov ah, 0Dh                     ; unlocked and freed
        mov dx, [hnd]
        call far [xms]
        mov ah, 0Ah
        mov dx, [hnd]
        call far [xms]
        say s_ok
        mov ax, 4C00h
        int 21h

bad:    mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; LOOPS times: FS loaded with paragraph 0, then the block's first dword read through it. CF on a mismatch.
read_loop:
        mov ebx, [lin]
        mov cx, LOOPS
.l:     xor ax, ax
        mov fs, ax
        cmp dword [fs:ebx], 55AA1234h
        jne .bad
        dec cx
        jnz .l
        clc
        ret
.bad:   stc
        ret

; LOOPS times: FS loaded with paragraph 0 and a dword read through it at 400h (inside 64 KiB), the last
; time at the block's address -- past FS's limit while it is 64 KiB, so that read is #GP, met once the
; loop is hot and translated: a translation still compiled with the 4 GiB reach would read it instead.
; The offset is made without a branch, so the loop stays one block. CF unless that read gave the pattern.
edge_loop:
        mov esi, [lin]
        sub esi, 400h
        mov cx, LOOPS
.l:     movzx edx, cx
        dec edx                         ; 0 on the last pass
        neg edx                         ; CF set unless it was 0
        sbb edx, edx
        not edx                         ; all ones on the last pass, else 0
        and edx, esi
        add edx, 400h
        xor ax, ax
        mov fs, ax
        mov eax, [fs:edx]
        dec cx
        jnz .l
        cmp eax, 55AA1234h
        jne .bad
        clc
        ret
.bad:   stc
        ret

; #GP in real mode (vector 0Dh, IRQ 5's): FS 4 GiB again, and back to the instruction that faulted.
gp_handler:
        push ds
        push bx
        push cs
        pop ds
        inc word [gps]
        mov bx, 10h
        call load_fs
        pop bx
        pop ds
        iret

; An undefined opcode (vector 6): counted, its address kept, and stepped over.
ud_handler:
        push bp
        mov bp, sp
        push ax
        inc word [cs:uds]
        mov ax, [bp + 2]
        mov [cs:udip], ax
        add word [bp + 2], 3
        pop ax
        pop bp
        iret

; Selector BX of the program's own GDT into FS (load_fs, or load_fs_lmsw entering through LMSW) or GS:
; into protected mode, the load, and out again, the hidden descriptor kept.
load_fs:
        mov byte [which], 0
        jmp switch
load_fs_lmsw:
        mov byte [which], 1
        jmp switch
load_gs:
        mov byte [which], 2
switch: pushf
        cli
        lgdt [gdtr]
        cmp byte [which], 1
        je .lmsw
        mov eax, cr0
        or al, 1
        mov cr0, eax
        jmp .in
.lmsw:  smsw ax
        or al, 1
        lmsw ax
.in:    jmp 08h:.pm                     ; CS from the program's own descriptor
.pm:    mov eax, cr0                    ; PE reads set in here
        test al, 1
        jz .out
        cmp byte [which], 2
        je .gs
        mov fs, bx
        jmp .out
.gs:    mov gs, bx
.out:   mov eax, cr0
        and al, 0FEh
        mov cr0, eax
        jmp far [rm_far]
.rm:    popf
        ret

        align 8
gdt:    dq 0
        dw 0FFFFh, 0, 9A00h, 0          ; 08h: this code, 64 KiB (its base filled in)
        dw 0FFFFh, 0, 9200h, 008Fh      ; 10h: data, base 0, 4 GiB
        dw 0FFFFh, 0, 9200h, 0000h      ; 18h: data, base 0, 64 KiB
        dw 01FFh, 0, 9200h, 0080h       ; 20h: data, base 0, 2 MiB (granularity 4 KiB)
gdt_end:
gdtr:   dw gdt_end - gdt - 1
        dd 0
rm_far: dw switch.rm, 0
mv:     dd 4                            ; XMS 0Bh: 4 bytes from the block's start into buf
hnd:    dw 0
        dd 0
        dw 0
        dw buf
mvseg:  dw 0
cs_lin  dd 0
xms     dd 0
lin     dd 0
old0d   dd 0
old6    dd 0
buf     dd 0
tmp6    dw 0, 0, 0
gps     dw 0
uds     dw 0
udip    dw 0
which   db 0
cur     dw 0
s_ok     db "UNREAL OK", 13, 10, "$"
s_real   db "UNREAL: real mode looks protected", 13, 10, "$"
s_xms    db "UNREAL: XMS", 13, 10, "$"
s_a20    db "UNREAL: XMS 04h", 13, 10, "$"
s_enter  db "UNREAL: into protected mode", 13, 10, "$"
s_sgdt   db "UNREAL: SGDT", 13, 10, "$"
s_write  db "UNREAL: write above 1 MB", 13, 10, "$"
s_kept   db "UNREAL: limit kept across loads", 13, 10, "$"
s_mixed  db "UNREAL: 2 MB limit", 13, 10, "$"
s_int0d  db "UNREAL: INT 0Dh retry", 13, 10, "$"
s_int6   db "UNREAL: INT 6 at an undefined opcode", 13, 10, "$"
