; gpmjit.com -- the program's own protected mode TRANSLATED (cpu16.c's gpm, jit16.c), for
; tools/hostchecks/dos16_hostcheck.py under `--manager himem`. Every step runs a loop hot enough for the
; JIT, then changes what a selector means behind it, as a program that rewrites its GDT does:
;  - a 32-bit loop through DS, its GDT entry moved to another buffer and DS reloaded with the SAME selector,
;    with a CLI and an STI in it, which a block does itself
;  - the same with DS loaded with another selector while the entry moves, then back (jit16.c's selectors
;    seen: the load back names another descriptor than DS held under it)
;  - the same after desc_gen moved while DS held the selector: the new generation knows it from DS alone
;  - DS holding SEL_ALT across a load that began a generation, a translated loop through it, then DS
;    away by a load of the selector that load bumped on, SEL_ALT's entry moved and DS back: the
;    generation must know SEL_ALT from DS's last load (jit16.c's gpm memo: no slot from a load that bumped)
;  - a far CALL to a code selector a hundred times, its entry moved to a second copy of the routine
;  - PUSHFD keeping IOPL 3, as a program at CPL 0 reads it
;  - single-step traps through its IDT in a hot loop: one after every instruction
;  - the 32-bit loop's case again in 16-bit code, whose blocks read their segments as they run
;  - in 16-bit code, a MOV SS the translated block called out, then POPF setting TF: the trap still comes
;    after the next instruction, not held back by the MOV SS
;  - a 32-bit loop switching DS between two segments each pass, null between them, a block for each
;    (jit16_sreg()'s status 3: on through the jump cache). An SMSW under the null DS ends a block, so the
;    dispatcher enters the next one, whose prologue has no base for DS: the block after it loads its own
;    on the way in (b->reseg), or would read through none
;  - a 16-bit loop reloading ONE selector each pass while its entry moves halfway: every load reads the table
;  - 16-bit far transfers in a hot loop -- a far CALL and RETF 2, the same through a 286 call gate, a JMP FAR --
;    the routine's entry moved halfway: each reads the table (jit16_gpm_far_to(), the gate jit16_gpm_far())
;  - a 16-bit far CALL in a hot loop whose routine's code is rewritten halfway by a store: the block it
;    went on into is dropped, and the call's far site (jit16.c) must not go on into it again
;  - a 16-bit far CALL through an LDT's selector in a hot loop, LLDT to another LDT halfway and, for the last
;    pass, to the same one cut short: the far site must ask the table loaded now, and its limit (one #GP)
;  - a translated load of a selector marked not present on the last pass: one #NP, at that MOV
;  - DS loaded in a hot loop with one of two selectors for ONE segment, which the block goes on past, and an
;    x87 load through it: FNSTENV's FDS is the selector DS holds, not the one the block was made under
;  - OUT and IN in a hot loop, CMOS's index then its data (jit16_port()), immediate and DX forms
;  - first, in real mode, REP MOVSB over overlapping bytes: down by one (each byte read before it is
;    written over), forward over the next ones (a fill: each byte read after it was written), and up by
;    one going backward
; Prints "GPMJIT OK" and ends with 0, or names the step that failed and ends with 1.
        bits 16
        cpu 386
        org 0x100

SEL_C32 equ 08h
SEL_D32 equ 10h
SEL_C16 equ 18h
SEL_D16 equ 20h
SEL_MOV32 equ 28h                       ; 32-bit data, moved from buf_a to buf_b
SEL_MOV16 equ 30h                       ; 16-bit data, the same
SEL_RTN equ 38h                         ; 32-bit code, moved from rtn_a to rtn_b
SEL_ALT equ 40h                         ; 32-bit data, moved to bump desc_gen
SEL_NP equ 48h                          ; 32-bit data, marked not present on np32's last pass
SEL_RTN16 equ 50h                       ; 16-bit code, moved from rtn16_a to rtn16_b
SEL_GATE16 equ 58h                      ; a 286 call gate to SEL_RTN16:0
SEL_LDTA equ 60h                        ; an LDT whose SEL_L is rtnl_a
SEL_LDTB equ 68h                        ; ...rtnl_b
SEL_LDTC equ 70h                        ; ...SEL_LDTB's, its limit short of SEL_L
SEL_LGDT equ 78h                        ; 16-bit code at rtnl_a, as SEL_L in the first LDT
SEL_L   equ SEL_LGDT | 4                ; ...the same index in the LDT: a far site that asked the GDT would go on
N equ 200
NT      equ 20000                       ; the single-step loop: some 300,000 instructions with its traps
NS equ 1000                             ; swap32's passes: its four blocks become hot one after another

start:  mov ah, 4Ah
        mov bx, 1000h
        int 21h
        cld                             ; overlapping copies, element by element as a 386 makes them
        mov si, mv_a + 1                ; "ABCDEFGH" one down: "BCDEFGHH"
        mov di, mv_a
        mov cx, 7
        rep movsb
        cmp dword [mv_a], "BCDE"
        jne .mv
        cmp dword [mv_a + 4], "FGHH"
        jne .mv
        mov si, mv_a                    ; ...its first byte forward over the next seven: "BBBBBBBB"
        mov di, mv_a + 1
        mov cx, 7
        rep movsb
        cmp dword [mv_a], "BBBB"
        jne .mv
        cmp dword [mv_a + 4], "BBBB"
        jne .mv
        std                             ; "ABCDEFGH" one up, backward: "AABCDEFG"
        mov si, mv_b + 6
        mov di, mv_b + 7
        mov cx, 7
        rep movsb
        cld
        cmp dword [mv_b], "AABC"
        jne .mv
        cmp dword [mv_b + 4], "DEFG"
        je .mv_ok
.mv:    mov dx, s_movs
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h
.mv_ok:
        mov [rm_far + 2], cs
        xor eax, eax
        mov ax, cs
        shl eax, 4
        mov [cs_lin], eax
        mov si, gdt + SEL_C32
        call set_base
        mov si, gdt + SEL_D32
        call set_base
        mov si, gdt + SEL_C16
        call set_base
        mov si, gdt + SEL_D16
        call set_base
        mov eax, [cs_lin]
        add eax, buf_a
        mov si, gdt + SEL_MOV32
        call set_lin
        mov eax, [cs_lin]
        add eax, buf_a
        mov si, gdt + SEL_MOV16
        call set_lin
        mov eax, [cs_lin]
        add eax, rtn_a
        mov si, gdt + SEL_RTN
        call set_lin
        mov eax, [cs_lin]
        add eax, rtn16_a
        mov si, gdt + SEL_RTN16
        call set_lin
        mov eax, [cs_lin]
        add eax, ldt_a
        mov si, gdt + SEL_LDTA
        call set_lin
        mov eax, [cs_lin]
        add eax, ldt_b
        mov si, gdt + SEL_LDTB
        call set_lin
        mov eax, [cs_lin]
        add eax, ldt_b
        mov si, gdt + SEL_LDTC
        call set_lin
        mov eax, [cs_lin]
        add eax, rtnl_a
        mov si, ldt_a + SEL_LGDT
        call set_lin
        mov eax, [cs_lin]
        add eax, rtnl_a
        mov si, gdt + SEL_LGDT
        call set_lin
        mov eax, [cs_lin]
        add eax, rtnl_b
        mov si, ldt_b + SEL_LGDT
        call set_lin
        mov eax, [cs_lin]
        add eax, gdt
        mov [gdtr + 2], eax
        mov eax, [cs_lin]
        add eax, idt
        mov [idtr + 2], eax
        mov word [cur], s_pm
        mov [sp_save], sp

        cli
        sidt [old_idtr]
        lgdt [gdtr]
        lidt [idtr]
        mov eax, cr0
        or al, 1
        mov cr0, eax
        jmp dword SEL_C32:pm32

        bits 32
pm32:   mov ax, SEL_D32
        mov ds, ax
        mov es, ax
        mov ss, ax
        movzx esp, word [sp_save]

        mov word [cur], s_d32           ; DS reloaded with the same selector, a new base
        mov ax, SEL_MOV32
        mov ds, ax
        call sum32
        cmp ebx, N * 1
        jne fail32
        mov eax, [es:cs_lin]
        add eax, buf_b
        mov esi, gdt + SEL_MOV32
        call set_lin32
        mov ax, SEL_MOV32
        mov ds, ax
        call sum32
        mov ax, SEL_D32
        mov ds, ax
        cmp ebx, N * 3
        jne fail32

        mov word [es:cur], s_away       ; DS away while the entry moves, then back
        mov eax, buf_a
        call mov32
        call sum32
        cmp ebx, N * 1
        jne fail32
        mov ax, SEL_D32
        mov ds, ax
        mov eax, [es:cs_lin]
        add eax, buf_b
        mov esi, gdt + SEL_MOV32
        call set_lin32
        mov ax, SEL_MOV32
        mov ds, ax
        call sum32
        cmp ebx, N * 3
        jne fail32

        mov word [es:cur], s_seed       ; desc_gen moved while DS holds the selector, then the entry moves
        mov eax, buf_a
        call mov32
        mov eax, [es:cs_lin]            ; SEL_ALT loaded, moved and loaded again: a new generation
        add eax, buf_a
        mov esi, gdt + SEL_ALT
        call set_lin32
        mov ax, SEL_ALT
        mov fs, ax
        mov eax, [es:cs_lin]
        add eax, buf_b
        mov esi, gdt + SEL_ALT
        call set_lin32
        mov ax, SEL_ALT
        mov fs, ax
        mov ax, SEL_D32                 ; the generation's first load, DS still SEL_MOV32 at buf_a
        mov gs, ax
        call sum32
        cmp ebx, N * 1
        jne fail32
        mov eax, [es:cs_lin]
        add eax, buf_b
        mov esi, gdt + SEL_MOV32
        call set_lin32
        mov ax, SEL_MOV32
        mov ds, ax
        call sum32
        mov ax, SEL_D32
        mov ds, ax
        mov fs, ax
        cmp ebx, N * 3
        jne fail32

        mov word [cur], s_bump          ; DS held across the load that began a generation
        mov eax, [cs_lin]               ; SEL_MOV32 at buf_a in FS, SEL_ALT at buf_a in DS
        add eax, buf_a
        mov esi, gdt + SEL_MOV32
        call set_lin32
        mov ax, SEL_MOV32
        mov fs, ax
        mov eax, [cs_lin]
        add eax, buf_a
        mov esi, gdt + SEL_ALT
        call set_lin32
        mov ax, SEL_ALT
        mov ds, ax
        mov eax, [es:cs_lin]            ; SEL_MOV32 moved and loaded into GS while FS holds the old one: a
        add eax, buf_b                  ; new generation, DS holding SEL_ALT
        mov esi, gdt + SEL_MOV32
        call set_lin32
        mov ax, SEL_MOV32
        mov gs, ax
        call sum32                      ; translated in this generation, through SEL_ALT at buf_a
        cmp ebx, N * 1
        jne fail32
        mov ax, SEL_MOV32               ; DS away, by the selector the generation began with
        mov ds, ax
        mov eax, [es:cs_lin]
        add eax, buf_b
        mov esi, gdt + SEL_ALT
        call set_lin32
        mov ax, SEL_ALT
        mov ds, ax
        call sum32
        mov ax, SEL_D32
        mov ds, ax
        mov fs, ax
        mov gs, ax
        cmp ebx, N * 3
        jne fail32

        mov word [cur], s_cs            ; a far CALL to one selector, its entry moved to another routine
        call calls
        cmp edx, N * 1
        jne fail32
        mov eax, [cs_lin]
        add eax, rtn_b
        mov esi, gdt + SEL_RTN
        call set_lin32
        call calls
        cmp edx, N * 2
        jne fail32

        mov word [cur], s_iopl          ; PUSHFD reads IOPL 3 back
        pushfd
        or dword [esp], 3000h
        popfd
        xor ebx, ebx
        mov ecx, N
.f:     pushfd
        pop eax
        and eax, 3000h
        add ebx, eax
        dec ecx
        jnz .f
        pushfd
        and dword [esp], ~3000h
        popfd
        cmp ebx, N * 3000h
        jne fail32

        mov word [cur], s_tf            ; a trap after each instruction while TF is set: the loop
        mov ecx, N                      ;   translated first, then stepped through many milliseconds, each
        call count32                    ;   of which begins by asking for a block to run
        mov dword [traps], 0
        mov ecx, NT
        pushfd
        or dword [esp], 100h
        popfd
        call count32
        pushfd
        and dword [esp], ~100h
        popfd
        cmp dword [traps], NT * 2
        jb fail32

        mov word [cur], s_swap          ; DS switched between two segments inside one hot loop
        mov eax, buf_a
        call mov32
        mov ax, SEL_D32
        mov ds, ax
        call swap32
        cmp ebx, NS * (1 + 7)
        jne fail32

        mov word [cur], s_np            ; a translated load of a selector gone not present: #NP there
        mov dword [nps], 0
        call np32
        cmp dword [nps], 1
        jne fail32
        cmp dword [np_eip], ..@np_at
        jne fail32

        mov word [cur], s_io            ; OUT and IN translated: CMOS's index, then its data
        call io32
        cmp ebx, N * (80h + 02h)
        jne fail32

        mov word [cur], s_fds           ; FDS after a load of another selector for the same segment
        mov eax, buf_a
        call mov32
        mov ax, SEL_D32
        mov ds, ax
        mov eax, [cs_lin]
        add eax, buf_a
        mov esi, gdt + SEL_ALT
        call set_lin32
        call fds32
        cmp ebx, N / 2 * (SEL_MOV32 + SEL_ALT)
        jne fail32
        call fds32_head                 ; ...and the load after it, before the loop's jump back to its head
        cmp ebx, N / 2 * (SEL_MOV32 + SEL_ALT)
        jne fail32

        jmp SEL_C16:pm16
fail32: jmp SEL_C16:back16

; SEL_MOV32 moved to EAX's offset here and loaded into DS.
mov32:  add eax, [es:cs_lin]
        mov esi, gdt + SEL_MOV32
        call set_lin32
        mov ax, SEL_MOV32
        mov ds, ax
        ret

; EBX = N times the dword at DS:0.
sum32:  xor ebx, ebx
        mov ecx, N
.l:     cli                             ; CLI and STI translated, not called out (the host check's stats)
        add ebx, [0]
        sti
        dec ecx
        jnz .l
        ret

; EBX = NS times the dword at SEL_MOV32:0 and the one at SEL_D32:seven, DS switched between them each
; pass, through the null selector, as WIN386 does.
count32:
        dec ecx
        jnz count32
        ret

swap32: xor ebx, ebx
        mov ecx, NS
.w:     mov ax, SEL_MOV32
        mov ds, ax
        add ebx, [0]
        xor ax, ax
        mov ds, ax
        smsw ax                         ; the interpreter's: a block made under DS null runs next
        mov ax, SEL_D32
        mov ds, ax
        add ebx, [seven]
        dec ecx
        jnz .w
        ret

; N loads of SEL_NP into FS; before the last its entry is marked not present: one #NP, at ..@np_at.
np32:   mov ecx, N
.p:     cmp ecx, 1
        jne .q
        and byte [gdt + SEL_NP + 5], 7Fh
.q:     mov ax, SEL_NP
..@np_at:
        mov fs, ax
        dec ecx
        jnz .p
        or byte [gdt + SEL_NP + 5], 80h
        mov ax, SEL_D32
        mov fs, ax
        ret

; EBX = N times CMOS's 15h and 16h (base memory: 80h, 02h), the first through IN AL, imm8 and the second
; through IN AL, DX.
io32:   xor ebx, ebx
        mov ecx, N
        mov dx, 71h
.i:     mov al, 15h
        out 70h, al
        in al, 71h
        movzx eax, al
        add ebx, eax
        mov al, 16h
        out 70h, al
        in al, dx
        movzx eax, al
        add ebx, eax
        dec ecx
        jnz .i
        ret

; EBX = the sum of FDS over N passes, DS SEL_MOV32 and SEL_ALT by turns and an FLD through it in each.
fds32:  fninit
        xor ebx, ebx
        mov ecx, N
        mov edi, SEL_ALT
        sub esp, 28
.x:     xor edi, SEL_ALT ^ SEL_MOV32
        mov eax, edi
        mov ds, ax
        fld dword [0]
        fstp st0
        fnstenv [esp]
        movzx eax, word [esp + 24]
        add ebx, eax
        dec ecx
        jnz .x
        add esp, 28
        mov ax, SEL_D32
        mov ds, ax
        ret

; The same with DS loaded at the loop's end: the block jumps back to its own head with the other selector.
fds32_head:
        xor ebx, ebx
        mov ecx, N
        mov edi, SEL_ALT
        mov ds, di
        sub esp, 28
.x:     fld dword [0]
        fstp st0
        fnstenv [esp]
        movzx eax, word [esp + 24]
        add ebx, eax
        xor edi, SEL_ALT ^ SEL_MOV32
        mov eax, edi
        mov ds, ax
        dec ecx
        jnz .x
        add esp, 28
        mov ax, SEL_D32
        mov ds, ax
        ret

; #NP (vector 0Bh): counted, its EIP kept, and the MOV FS, AX that raised it (2 bytes) stepped over.
np_trap: push ds
        push eax
        mov ax, SEL_D32
        mov ds, ax
        inc dword [nps]
        mov eax, [esp + 12]             ; EIP, under EAX, DS and the error code
        mov [np_eip], eax
        add dword [esp + 12], 2
        pop eax
        pop ds
        add esp, 4                      ; the error code
        iretd

; #GP (vector 0Dh): counted, and the 16-bit far CALL that raised it (5 bytes) stepped over.
gp_trap: push ds
        push eax
        mov ax, SEL_D32
        mov ds, ax
        inc dword [gps]
        add dword [esp + 12], 5         ; EIP, under EAX, DS and the error code
        pop eax
        pop ds
        add esp, 4                      ; the error code
        iretd

; EDX = the sum of N far calls' EAX.
calls:  xor edx, edx
        mov ecx, N
.c:     call SEL_RTN:0
        add edx, eax
        dec ecx
        jnz .c
        ret

; The GDT entry at ESI based at EAX, through ES.
set_lin32:
        mov [es:esi + 2], ax
        shr eax, 16
        mov [es:esi + 4], al
        mov [es:esi + 7], ah
        ret

; Single-step (vector 1): counted. With tf_once, a trap at ..@after_dec counted apart and TF cleared.
trap1:  push ds
        push eax
        mov ax, SEL_D32
        mov ds, ax
        inc dword [traps]
        cmp byte [tf_once], 0
        je .r
        cmp dword [esp + 8], ..@after_dec  ; the return EIP, under DS and EAX
        jne .c
        inc dword [traps16]
.c:     and dword [esp + 16], ~100h     ; EFLAGS
.r:     pop eax
        pop ds
        iretd

rtn_a:  mov eax, 1
        retf
rtn_b:  mov eax, 2
        retf

        bits 16
pm16:   mov ax, SEL_D16
        mov ss, ax
        mov es, ax

        mov word [es:cur], s_skip       ; a called-out MOV SS holds back no later trap
        mov byte [es:tf_once], 1
        mov dword [es:traps16], 0
        mov cx, N
.s:     mov ax, ss
        mov ss, ax
        push word 0102h                 ; TF
        popf
        dec cx
..@after_dec:
        jnz .s
        mov byte [es:tf_once], 0
        cmp dword [es:traps16], N
        jne back16

        mov word [es:cur], s_d16
        mov eax, [es:cs_lin]
        add eax, buf_a
        mov si, gdt + SEL_MOV16
        call set_lin16
        mov ax, SEL_MOV16
        mov ds, ax
        call sum16
        cmp bx, N * 1
        jne back16
        mov eax, [es:cs_lin]
        add eax, buf_b
        mov si, gdt + SEL_MOV16
        call set_lin16
        mov ax, SEL_MOV16
        mov ds, ax
        call sum16
        cmp bx, N * 3
        jne back16

        mov word [es:cur], s_same       ; one selector reloaded each pass while its entry moves halfway
        mov eax, [es:cs_lin]
        add eax, buf_a
        mov si, gdt + SEL_MOV16
        call set_lin16
        call same16
        cmp bx, N / 2 * 1 + N / 2 * 3
        jne back16

        mov word [es:cur], s_far16      ; 16-bit far CALL, a gate's, RETF 2 and JMP FAR, the entry moved halfway
        call far16
        cmp dx, N / 2 * 2 * 1 + N / 2 * 2 * 2 + N
        jne back16

        mov word [es:cur], s_smc16      ; a far CALL whose routine's code is rewritten halfway
        call smc16
        cmp dx, N / 2 * 1 + N / 2 * 2
        jne back16

        mov word [es:cur], s_ldt16      ; a far CALL through the LDT, another LDT halfway, a short one last
        call ldt16
        cmp dx, N / 2 * 1 + (N / 2 - 1) * 2
        jne back16
        cmp dword [es:gps], 1
        jne back16
        mov word [es:cur], s_ok

back16: mov ax, SEL_D16                 ; 64 KiB, 16-bit, before PE goes
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov eax, cr0
        and al, 0FEh
        mov cr0, eax
        jmp far [rm_far]
rm:     mov ax, cs
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, [sp_save]
        lidt [old_idtr]
        sti
        mov dx, [cur]
        mov ah, 9
        int 21h
        cmp word [cur], s_ok
        jne .bad
        mov ax, 4C00h
        int 21h
.bad:   mov ax, 4C01h
        int 21h

; BX = N times the word at DS:0.
sum16:  xor bx, bx
        mov cx, N
.l:     add bx, [0]
        dec cx
        jnz .l
        ret

; BX = the word at SEL_MOV16:0 N times, SEL_MOV16 loaded again each pass and its entry moved to buf_b
; after the first half.
same16: xor bx, bx
        mov cx, N
.l:     mov ax, SEL_MOV16
        mov ds, ax
        add bx, [0]
        cmp cx, N / 2 + 1
        jne .n
        push bx
        mov eax, [es:cs_lin]
        add eax, buf_b
        mov si, gdt + SEL_MOV16
        call set_lin16
        pop bx
.n:     dec cx
        jnz .l
        ret

; DX = N passes of a far CALL and a gate's CALL (each AX: 1, then 2 once the entry moved) and a JMP FAR's 1.
far16:  xor dx, dx
        mov cx, N
.l:     push word 0                     ; RETF 2's
        call SEL_RTN16:0
        add dx, ax
        push word 0
        call SEL_GATE16:0
        add dx, ax
        jmp SEL_C16:.j
.j:     inc dx
        cmp cx, N / 2 + 1
        jne .n
        push dx
        mov eax, [es:cs_lin]
        add eax, rtn16_b
        mov si, gdt + SEL_RTN16
        call set_lin16
        pop dx
.n:     dec cx
        jnz .l
        ret

rtn16_a: mov ax, 1
        retf 2
rtn16_b: mov ax, 2
        retf 2

; DX = N passes of a far CALL to rtn16_c, whose MOV AX's immediate a store makes 2 halfway (1 again first,
; for a second run). The routine has its code lines to itself: the store drops its block alone.
smc16:  mov byte [es:rtn16_c + 1], 1
        xor dx, dx
        mov cx, N
.l:     call SEL_C16:rtn16_c
        add dx, ax
        cmp cx, N / 2 + 1
        jne .n
        mov byte [es:rtn16_c + 1], 2
.n:     dec cx
        jnz .l
        ret

; DX = N passes of a far CALL to SEL_L:0: rtnl_a's half, rtnl_b's, and the last refused (AX 0, one #GP).
ldt16:  mov ax, SEL_LDTA
        lldt ax
        xor dx, dx
        mov cx, N
.l:     xor ax, ax
        call SEL_L:0
        add dx, ax
        mov bx, SEL_LDTB
        cmp cx, N / 2 + 1
        je .t
        mov bx, SEL_LDTC
        cmp cx, 2
        jne .n
.t:     lldt bx
.n:     dec cx
        jnz .l
        xor ax, ax
        lldt ax
        ret

rtnl_a: mov ax, 1
        retf
rtnl_b: mov ax, 2
        retf

        align 64
rtn16_c: mov ax, 1
        retf
        align 64

; The GDT entry at SI based at EAX, through ES.
set_lin16:
        mov [es:si + 2], ax
        shr eax, 16
        mov [es:si + 4], al
        mov [es:si + 7], ah
        ret

set_base:                               ; the descriptor at SI based at this segment
        mov eax, [cs_lin]
set_lin:                                ; ...or at EAX
        mov [si + 2], ax
        shr eax, 16
        mov [si + 4], al
        mov [si + 7], ah
        ret

        align 8
gdt:    dq 0
        dw 0FFFFh, 0, 9A00h, 0040h      ; 08h: 32-bit code here
        dw 0FFFFh, 0, 9200h, 0040h      ; 10h: 32-bit data here (a big stack)
        dw 0FFFFh, 0, 9A00h, 0000h      ; 18h: 16-bit code here
        dw 0FFFFh, 0, 9200h, 0000h      ; 20h: 16-bit data here, 64 KiB, for real mode after
        dw 000Fh, 0, 9200h, 0040h       ; 28h: 32-bit data, 16 bytes, at buf_a then buf_b
        dw 000Fh, 0, 9200h, 0000h       ; 30h: 16-bit data, the same
        dw 000Fh, 0, 9A00h, 0040h       ; 38h: 32-bit code, at rtn_a then rtn_b
        dw 000Fh, 0, 9200h, 0040h       ; 40h: 32-bit data, 16 bytes, moved
        dw 000Fh, 0, 9200h, 0040h       ; 48h: 32-bit data, 16 bytes, made not present
        dw 000Fh, 0, 9A00h, 0000h       ; 50h: 16-bit code, at rtn16_a then rtn16_b
        dw 0, SEL_RTN16, 8400h, 0       ; 58h: a 286 call gate to 50h:0, DPL 0, no parameters
        dw 007Fh, 0, 8200h, 0           ; 60h: an LDT, ldt_a
        dw 007Fh, 0, 8200h, 0           ; 68h: ...ldt_b
        dw 0077h, 0, 8200h, 0           ; 70h: ...ldt_b, its last entry cut off
        dw 000Fh, 0, 9A00h, 0           ; 78h: 16-bit code, at rtnl_a
gdt_end:
ldt_a:  times 15 dq 0
        dw 000Fh, 0, 9A00h, 0           ; 7Ch: 16-bit code, at rtnl_a
ldt_b:  times 15 dq 0
        dw 000Fh, 0, 9A00h, 0           ; ...at rtnl_b
idt:    dq 0
        dw trap1, SEL_C32, 8E00h, 0     ; 01h: single-step, a 386 interrupt gate
        times 9 dq 0                    ; 02h-0Ah
        dw np_trap, SEL_C32, 8E00h, 0   ; 0Bh: segment not present
        dq 0
        dw gp_trap, SEL_C32, 8E00h, 0   ; 0Dh: general protection
idt_end:
gdtr:   dw gdt_end - gdt - 1
        dd 0
idtr:   dw idt_end - idt - 1
        dd 0
old_idtr: dw 0
        dd 0
rm_far: dw rm, 0
sp_save dw 0
cs_lin  dd 0
traps   dd 0
traps16 dd 0
tf_once db 0
cur     dw 0
nps     dd 0
np_eip  dd 0
gps     dd 0
seven   dd 7
mv_a    db "ABCDEFGH"
mv_b    db "ABCDEFGH"
        align 16
buf_a   dd 1, 0, 0, 0
buf_b   dd 3, 0, 0, 0
s_ok    db "GPMJIT OK", 13, 10, "$"
s_pm    db "GPMJIT: into protected mode", 13, 10, "$"
s_d32   db "GPMJIT: DS reloaded with a moved entry, 32-bit", 13, 10, "$"
s_cs    db "GPMJIT: a far call to a moved code entry", 13, 10, "$"
s_away  db "GPMJIT: DS back to a selector moved while it held another", 13, 10, "$"
s_seed  db "GPMJIT: DS reloaded with a moved entry held since an earlier generation", 13, 10, "$"
s_bump  db "GPMJIT: DS held across the load that began a generation, its entry moved", 13, 10, "$"
s_iopl  db "GPMJIT: PUSHFD keeps IOPL", 13, 10, "$"
s_tf    db "GPMJIT: single-step traps", 13, 10, "$"
s_skip  db "GPMJIT: a trap after a called-out MOV SS", 13, 10, "$"
s_d16   db "GPMJIT: DS reloaded with a moved entry, 16-bit", 13, 10, "$"
s_swap  db "GPMJIT: DS switched between two segments in a hot loop", 13, 10, "$"
s_np    db "GPMJIT: #NP from a translated segment load", 13, 10, "$"
s_io    db "GPMJIT: OUT and IN translated", 13, 10, "$"
s_fds   db "GPMJIT: the x87's data selector after DS took another for the same segment", 13, 10, "$"
s_same  db "GPMJIT: one selector reloaded while its entry moves, 16-bit", 13, 10, "$"
s_far16 db "GPMJIT: 16-bit far transfers to a moved code entry", 13, 10, "$"
s_smc16 db "GPMJIT: a 16-bit far call into code rewritten after it was translated", 13, 10, "$"
s_ldt16 db "GPMJIT: a 16-bit far call through an LDT switched and cut short", 13, 10, "$"
s_movs  db "GPMJIT: REP MOVSB over overlapping bytes", 13, 10, "$"
