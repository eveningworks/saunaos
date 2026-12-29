; pgjit.com -- TRANSLATED CODE UNDER PAGING, in V86 mode and at ring 3 (jit16_x86.c's pg_probe(),
; jit16.c's link() and jump cache), for tools/hostchecks/dos16_hostcheck.py under `--manager himem`.
; Every step runs its code 200 times first, so the JIT has translated it (its threshold is 50 arrivals),
; then changes what that code meets under it:
;
; ring 0, 32-bit: two pages sharing one entry of the soft TLB (1 MiB apart) read in turn, each its own
; frame's value; a page read until its entry is in the TLB clean, then written: D set; a dword stored
; across into a page mapped onto another frame, half in each; a block on one page jumping to a block on
; the next, that page then mapped onto a frame holding other code after a CR3 load: the new code runs;
; a 16-bit far CALL into a code segment on a page then remapped by INVLPG alone, and back by a CR3 load
; (jit16.c's far site); a near CALL through a register into a page remapped by INVLPG: the new code runs each time; a store
; through a second linear page onto translated code's frame: the code changes.
;
; ring 3, 16-bit, IOPL 0: CLI in a loop, every one #GP; a store loop whose last store lands on a ring-0
; page: #PF 7 (present, write, user) once, at that store. V86 mode, IOPL 3: a load loop through a page
; mapped onto another frame, and a store loop ending on a ring-0 page, #PF 7; then OUT to port E0h, which
; the I/O bitmap traps, 200 times, the PIT's channel 2 timing the first 40 (interpreted: below the
; threshold) and the last 40 (translated): each OUT the monitor skips is an instruction run, counted
; the same either way, so the two spans agree (run under --cycles 1000, a PIT tick about an instruction).
; Then one value, 0043h, as ring 3's stack selector and V86 mode's paragraph in turn -- ring 3, V86 mode,
; ring 3, each a hot loop reading through SS, no TLB flush between: each reads its own segment (jit16.c's
; c->jseg, kept per mode). SS, since an outward IRET and leaving V86 mode null DS, ES, FS and GS. Then
; V86 mode with DS 0010h, the value ring 0's DS held as the IRETD set it, and ring 3 again. Ring 0
; carries DS through that trip into V86 mode: a CR3 load while DS holds SEL_MOV, a hot loop through it,
; its entry moved, V86 mode and back, DS loaded with SEL_MOV again -- the loop reads the moved one (the
; selectors V86 mode's entry leaves are recorded, jit16_seen_regs()).
; Back to real mode; prints "PGJIT OK" and ends with 0, or names the step that failed with 1.
        bits 16
        cpu 486
        org 0x100

SEL_C32 equ 08h
SEL_D32 equ 10h
SEL_C16 equ 18h
SEL_D16 equ 20h
SEL_FLAT equ 28h
SEL_TSS equ 30h
SEL_C3 equ 38h | 3
SEL_D3 equ 40h | 3
SEL_MOV equ 48h                         ; 32-bit data, 16 bytes, at bufa then bufb
SEL_J16 equ 50h                         ; 16-bit code on page J
STACK0 equ 0FFF0h                       ; ring 0's stack top (the TSS's ESP0)
STACK3 equ 0FC00h                       ; ring 3's
STACKV equ 0F800h                       ; V86 mode's
N equ 200                               ; each loop's passes: past the JIT's threshold
MAGIC equ 5A3Ch                         ; the word ring 3 reads through SEL_D3

; Ring 0's hot code reaches the pages through DS made flat: a 32-bit block leaves an ES operand to the
; interpreter, which would test nothing translated.
%macro flat 0
        mov ax, SEL_FLAT
        mov ds, ax
%endmacro
%macro own 0
        mov ax, SEL_D32
        mov ds, ax
%endmacro

P_PD equ 0                              ; the page directory
P_PT equ 1                              ; its one table: the first 4 MiB
P_A equ 2                               ; data, the crossing's left; later ring 0's alone
P_B equ 3                               ; ...its right, mapped onto Z; later V86 mode's loads
P_Z equ 4
P_C1 equ 5                              ; a block at its end jumping into C2
P_C2 equ 6
P_C3 equ 7                              ; C2's other code
P_J equ 8                               ; code called through a register
N_PAGES equ 9

start:  mov ah, 4Ah
        mov bx, 1000h
        int 21h
        mov [rm_far + 2], cs
        mov [rm_seg], cs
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
        mov si, gdt + (SEL_C3 & 0F8h)
        call set_base
        mov si, gdt + (SEL_D3 & 0F8h)
        call set_base
        mov eax, [cs_lin]
        add eax, bufa
        mov si, gdt + SEL_MOV
        call set_lin
        mov eax, [cs_lin]
        add eax, tss
        mov si, gdt + SEL_TSS
        call set_lin
        mov eax, [cs_lin]
        add eax, gdt
        mov [gdtr + 2], eax
        mov eax, [cs_lin]
        add eax, idt
        mov [idtr + 2], eax
        mov eax, [cs_lin]               ; the pages: linear, and as offsets in this segment
        add eax, pagebuf + 0FFFh
        and eax, ~0FFFh
        xor bx, bx
.pg:    mov [pages + bx], eax
        mov edx, eax
        sub edx, [cs_lin]
        mov [offs + bx], edx
        add eax, 1000h
        add bx, 4
        cmp bx, N_PAGES * 4
        jb .pg
        mov eax, [pages + P_J * 4]
        mov si, gdt + SEL_J16
        call set_lin
        mov si, gates
.gate:  lodsw
        cmp ax, 0FFFFh
        je .gates_done
        mov bx, ax
        shl bx, 3
        add bx, idt
        lodsw
        mov [bx], ax
        mov word [bx + 2], SEL_C32
        lodsw
        mov [bx + 4], ax
        jmp .gate
.gates_done:
        mov dword [tss + 4], STACK0
        mov word [tss + 8], SEL_D32
        mov word [tss + 66h], iomap - tss
        mov byte [iomap + 0E0h / 8], 1  ; port E0h trapped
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
        mov ss, ax
        mov esp, STACK0
        mov ax, SEL_FLAT
        mov es, ax
        mov ax, SEL_TSS
        ltr ax

        mov edi, [pages + P_PD * 4]     ; the directory's first entry, a table mapping 4 MiB to itself
        xor eax, eax
        mov ecx, 1024
        rep stosd
        mov eax, [pages + P_PT * 4]
        or eax, 7
        mov edx, [pages + P_PD * 4]
        mov [es:edx], eax
        mov edi, [pages + P_PT * 4]
        mov eax, 7
        mov ecx, 1024
.map:   stosd
        add eax, 1000h
        loop .map
        mov eax, [pages + P_PD * 4]
        mov cr3, eax
        mov eax, cr0
        or eax, 80000000h
        mov cr0, eax
        jmp .paging
.paging:

        mov word [cur], s_tag           ; A and A + 1 MiB (one TLB entry) onto A and B, read in turn
        mov eax, [pages + P_A * 4]
        mov dword [es:eax], 11111111h
        mov eax, [pages + P_B * 4]
        mov dword [es:eax], 22222222h
        mov eax, [pages + P_A * 4]
        add eax, 100000h
        call pte_of
        mov ecx, [pages + P_B * 4]
        or ecx, 7
        mov [es:ebx], ecx
        call flush
        mov esi, [pages + P_A * 4]
        lea edi, [esi + 100000h]
        flat
        mov ecx, N
.tag:   call rd2
        cmp eax, 33333333h
        jne fail
        loop .tag
        own

        mov word [cur], s_dirty         ; A read until its entry is in the TLB clean, then written
        mov esi, [pages + P_Z * 4]      ; the two made hot elsewhere first
        flat
        mov ecx, N
.rdh:   call rd32
        call wr32
        loop .rdh
        own
        mov eax, [pages + P_A * 4]
        call pte_of
        and dword [es:ebx], ~60h
        call flush
        mov esi, [pages + P_A * 4]
        flat
        call rd32
        own
        test byte [es:ebx], 40h
        jnz fail
        flat
        mov eax, 5A5A5A5Ah
        call wr32
        own
        test byte [es:ebx], 40h
        jz fail
        cmp dword [es:esi], 5A5A5A5Ah
        jne fail

        mov word [cur], s_cross         ; B onto Z: a dword across A's end lands in A and Z
        mov eax, [pages + P_B * 4]
        call pte_of
        mov ecx, [pages + P_Z * 4]
        or ecx, 7
        mov [es:ebx], ecx
        call flush
        mov edx, [pages + P_Z * 4]
        mov dword [es:edx], 0
        mov esi, [pages + P_A * 4]
        add esi, 0FFEh
        flat
        mov eax, 11223344h
        call wr32
        own
        mov edx, [pages + P_A * 4]
        cmp word [es:edx + 0FFEh], 3344h
        jne fail
        mov edx, [pages + P_Z * 4]
        cmp word [es:edx], 1122h
        jne fail
        mov eax, [pages + P_B * 4]      ; B back onto its own frame
        call pte_of
        mov ecx, eax
        or ecx, 7
        mov [es:ebx], ecx
        call flush

        mov word [cur], s_chain         ; C1's end jumps into C2; C2 then onto C3, after a CR3 load
        mov edi, [pages + P_C1 * 4]
        add edi, 0FF0h
        mov esi, blk1
        mov ecx, blk1_end - blk1
        call copy
        mov edi, [pages + P_C2 * 4]
        mov esi, blk2
        mov ecx, blk2_end - blk2
        call copy
        mov edi, [pages + P_C3 * 4]
        mov esi, blk3
        mov ecx, blk3_end - blk3
        call copy
        mov ebp, N
.ch1:   mov ecx, [offs + P_C1 * 4]
        add ecx, 0FF0h
        call ecx
        cmp eax, 11h
        jne fail
        dec ebp
        jnz .ch1
        mov eax, [pages + P_C2 * 4]
        call pte_of
        mov ecx, [pages + P_C3 * 4]
        or ecx, 7
        mov [es:ebx], ecx
        call flush
        mov ebp, N
.ch2:   mov ecx, [offs + P_C1 * 4]
        add ecx, 0FF0h
        call ecx
        cmp eax, 21h
        jne fail
        dec ebp
        jnz .ch2

        mov word [cur], s_invlpg16      ; a 16-bit far CALL into J, then J mapped onto Z by INVLPG alone
        mov edi, [pages + P_J * 4]
        mov esi, blkj16
        mov ecx, blkj16_end - blkj16
        call copy
        mov edi, [pages + P_Z * 4]
        mov esi, blkz16
        mov ecx, blkz16_end - blkz16
        call copy
        call SEL_C16:jfar16
        cmp dx, N * 5
        jne fail
        mov eax, [pages + P_J * 4]
        call pte_of
        mov ecx, [pages + P_Z * 4]
        or ecx, 7
        mov [es:ebx], ecx
        mov ecx, [pages + P_J * 4]
        sub ecx, [cs_lin]
        invlpg [ecx]
        call SEL_C16:jfar16
        cmp dx, N * 6
        jne fail
        mov word [cur], s_cr3_16        ; J back on its own frame by a CR3 load
        mov eax, [pages + P_J * 4]
        call pte_of
        mov ecx, eax
        or ecx, 7
        mov [es:ebx], ecx
        call flush
        call SEL_C16:jfar16
        cmp dx, N * 5
        jne fail

        mov word [cur], s_invlpg        ; J called through a register, then mapped onto Z by INVLPG
        mov edi, [pages + P_J * 4]
        mov esi, blkj
        mov ecx, blkj_end - blkj
        call copy
        mov edi, [pages + P_Z * 4]
        mov esi, blkz
        mov ecx, blkz_end - blkz
        call copy
        mov ebp, N
.j1:    mov ecx, [offs + P_J * 4]
        call ecx
        cmp eax, 5
        jne fail
        dec ebp
        jnz .j1
        mov eax, [pages + P_J * 4]
        call pte_of
        mov ecx, [pages + P_Z * 4]
        or ecx, 7
        mov [es:ebx], ecx
        mov ecx, [pages + P_J * 4]
        sub ecx, [cs_lin]
        invlpg [ecx]                    ; through DS: its base is this segment's
        mov ebp, N
.j2:    mov ecx, [offs + P_J * 4]
        call ecx
        cmp eax, 6
        jne fail
        dec ebp
        jnz .j2

        mov word [cur], s_alias         ; J back on its frame; a store through J + 1 MiB onto it
        mov eax, [pages + P_J * 4]
        call pte_of
        mov ecx, eax
        or ecx, 7
        mov [es:ebx], ecx
        add eax, 100000h
        call pte_of
        mov [es:ebx], ecx
        call flush
        mov ecx, [offs + P_J * 4]
        call ecx
        cmp eax, 5
        jne fail
        mov edx, [pages + P_J * 4]
        mov dword [es:edx + 100001h], 7 ; mov eax, imm32's operand, through the second page
        mov ecx, [offs + P_J * 4]
        call ecx
        cmp eax, 7
        jne fail

        mov word [cur], s_ring3         ; A ring 0's alone, then IRETD outward: ring 3, IOPL 0, IF clear
        mov eax, [pages + P_A * 4]
        call pte_of
        and dword [es:ebx], ~4
        call flush
        mov dword [pf_fix], 4
        mov dword [pf_hits], 0
        push dword SEL_D3
        push dword STACK3
        push dword 0002h
        push dword SEL_C3
        push dword ring3
        iretd

; #PF: CR2 and the error code kept, pf_fix's bits set in the page's entry, the instruction again.
pf:     push ds
        push es
        pushad
        mov ax, SEL_D32
        mov ds, ax
        mov ax, SEL_FLAT
        mov es, ax
        mov eax, cr2
        mov [pf_cr2], eax
        mov ecx, [esp + 40]
        mov [pf_err], ecx
        inc dword [pf_hits]
        call pte_of
        mov ecx, [pf_fix]
        or [es:ebx], ecx
        call flush
        popad
        pop es
        pop ds
        add esp, 4
        iretd

; #GP: ring 3's CLI counted and skipped; anything else fails.
gp:     push ds
        push eax
        push esi
        mov ax, SEL_D32
        mov ds, ax
        test dword [esp + 24], 20000h   ; from V86 mode: its OUT to E0h, skipped
        jnz .v86
        cmp dword [esp + 20], SEL_C3    ; CS, past the error code and EIP
        jne fail
        movzx esi, word [esp + 16]      ; ring 3's IP: its CS has this segment's base
        cmp byte [esi], 0FAh
        jne fail
        inc dword [n_cli]
        inc dword [esp + 16]
        jmp .out
.v86:   movzx esi, word [esp + 16]      ; V86 mode's IP: its CS is this segment
        cmp word [esi], 0E0E6h          ; out 0E0h, al
        jne fail
        add dword [esp + 16], 2
.out:   pop esi
        pop eax
        pop ds
        add esp, 4
        iretd

; IRQs 0-7 (vectors 08h-0Fh, #GP's 0Dh and #PF's 0Eh aside): none expected with IF clear; answered.
irq:    push eax
        mov al, 20h
        out 20h, al
        pop eax
        iretd

; INT FEh from ring 3 (a DPL 3 gate): the CLIs counted, then V86 mode, IOPL 3, IF clear.
r3done: mov ax, SEL_D32
        mov ds, ax
        mov ax, SEL_FLAT                ; IRET outward made ES null
        mov es, ax
        mov esp, STACK0
        cmp word [failed], 0            ; ring 3's own check named its step
        jne teardown
        cmp dword [n_cli], N
        jne fail
        mov word [cur], s_v86
        mov eax, [pages + P_B * 4]      ; B onto Z for V86 mode's loads; A ring 0's again
        call pte_of
        mov ecx, [pages + P_Z * 4]
        or ecx, 7
        mov [es:ebx], ecx
        mov edx, [pages + P_Z * 4]
        mov dword [es:edx + 10h], 0C3C3C3C3h
        mov eax, [pages + P_A * 4]
        call pte_of
        and dword [es:ebx], ~4
        call flush
        mov dword [pf_hits], 0
        movzx eax, word [rm_seg]
        push dword 0                    ; GS
        push dword 0                    ; FS
        push eax                        ; DS
        push eax                        ; ES
        push eax                        ; SS
        push dword STACKV
        push dword 23002h
        push eax                        ; CS
        push dword v86a
        iretd

; INT FCh from V86 mode or ring 3 (a DPL 3 gate): s_same's next hop -- ring 3 at r3c, V86 mode at v86c,
; ring 3 at r3d, V86 mode at v86d, ring 3 at r3d again. A load refreshes c->jseg by itself and a CR3 load
; starts a generation, so only the way to v86d leaves the mode alone to tell a stale entry: no flush, and DS
; 0010h on both sides of an IRETD that sets it -- ring 0's selector, then V86 mode's paragraph.
hop:    mov ax, SEL_D32
        mov ds, ax
        mov esp, STACK0
        inc dword [hops]
        cmp dword [hops], 2
        je .v86
        cmp dword [hops], 4
        je .same
        cmp dword [hops], 5
        jne .sum
        mov ax, SEL_FLAT                ; v86d read its own paragraph's word at every pass
        mov es, ax
        movzx eax, word [es:SEL_D32 * 16 + magic]
        cmp ax, MAGIC                   ; the two alike would show nothing
        je fail
        imul eax, eax, N
        cmp ax, bx
        jne fail
.sum:
        mov [v86sum], bx                ; the third hop's: V86 mode's sum through 0043h
        cmp dword [hops], 3
        jne .r3
        mov ax, SEL_MOV                 ; ...and DS SEL_MOV again, its entry moved before V86 mode
        mov ds, ax
        call summov
        mov ax, SEL_D32
        mov ds, ax
        cmp ebx, N * 9
        jne fail
.r3:    push dword SEL_D3
        push dword STACK3
        push dword 0002h
        push dword SEL_C3
        cmp dword [hops], 1
        je .first
        push dword r3d
        iretd
.first: push dword r3c
        iretd
.same:  movzx eax, word [rm_seg]
        push dword 0                    ; GS
        push dword 0                    ; FS
        push dword SEL_D32              ; DS: what ring 0's holds now, a paragraph there
        push eax                        ; ES
        push eax                        ; SS
        push dword STACKV
        push dword 23002h
        push eax                        ; CS
        push dword v86d
        iretd
.v86:   mov ax, SEL_FLAT
        mov es, ax
        mov ax, SEL_MOV                 ; DS SEL_MOV from before a new generation, read hot in it
        mov ds, ax
        call flush
        call summov
        cmp ebx, N * 7
        jne fail
        mov eax, [ss:cs_lin]            ; SEL_MOV moved to bufb, through ES: no load in this generation
        add eax, bufb
        mov edx, [ss:cs_lin]
        add edx, gdt + SEL_MOV
        mov [es:edx + 2], ax
        shr eax, 16
        mov [es:edx + 4], al
        mov [es:edx + 7], ah
        movzx eax, word [ss:rm_seg]
        push dword 0                    ; GS
        push dword 0                    ; FS
        push eax                        ; DS
        push eax                        ; ES
        push dword 2000h                ; SS: a base unlike SEL_D3's, whatever c->jseg keeps of it
        push dword STACKV
        push dword 23002h
        push eax                        ; CS
        push dword v86c
        iretd

; INT FDh from V86 mode through a DPL 3 gate: out of V86 mode, paging off, back to real mode.
v86done:
        mov ax, SEL_D32
        mov ds, ax
        mov eax, cr0
        and eax, 7FFFFFFFh
        mov cr0, eax
        jmp teardown

fail:   mov ax, SEL_D32
        mov ds, ax
        mov word [failed], 1
        mov eax, cr0
        and eax, 7FFFFFFFh
        mov cr0, eax
teardown:
        cli
        mov ax, SEL_D32
        mov ds, ax
        mov ss, ax
        mov esp, STACK0
        jmp SEL_C16:pm16

rd2:    mov eax, [esi]                  ; two pages' dwords added (DS flat)
        add eax, [edi]
        ret
rd32:   mov eax, [esi]
        ret
wr32:   mov [esi], eax
        ret

pte_of: mov ebx, eax                    ; EAX's page table entry, as a flat address in EBX
        shr ebx, 12
        shl ebx, 2
        add ebx, [pages + P_PT * 4]
        ret

summov: xor ebx, ebx                    ; EBX = N times the dword at DS:0
        mov ecx, N
.l:     add ebx, [0]
        dec ecx
        jnz .l
        ret

flush:  push eax
        mov eax, cr3
        mov cr3, eax
        pop eax
        ret

copy:   push esi                        ; ECX bytes from DS:ESI to ES:EDI
.c:     mov al, [esi]
        mov [es:edi], al
        inc esi
        inc edi
        loop .c
        pop esi
        ret

; Code copied into the pages.
blk1:   mov eax, 1                      ; at C1 + FF0h: on into C2's first byte
        db 0E9h                         ; jmp near, ending at FFAh: +6 is C2's offset 0
        dd 6
blk1_end:
blk2:   add eax, 10h
        ret
blk2_end:
blk3:   add eax, 20h
        ret
blk3_end:
blkj:   mov eax, 5
        ret
blkj_end:
blkz:   mov eax, 6
        ret
blkz_end:

; --- ring 0, 16-bit -------------------------------------------------------------------------------
        bits 16
; DX = N passes of a far CALL into page J's code segment; back to 32-bit code.
jfar16: xor dx, dx
        mov cx, N
.l:     call SEL_J16:0
        add dx, ax
        loop .l
        o32 retf

blkj16: mov ax, 5
        retf
blkj16_end:
blkz16: mov ax, 6
        retf
blkz16_end:

; --- ring 3, 16-bit ---------------------------------------------------------------------------------
ring3:  mov ax, SEL_D3
        mov ds, ax
        mov word [cur], s_user3         ; stores into B, then one into ring 0's A: #PF 7 at that one
        mov cx, N
.st:    mov bx, [offs + P_B * 4]
        call st8
        loop .st
        mov bx, [offs + P_A * 4]
        call st8
        cmp dword [pf_hits], 1
        jne .bad
        cmp dword [pf_err], 7
        jne .bad
        cmp byte [bx], 0A5h
        jne .bad
        mov word [cur], s_cli           ; CLI above IOPL: every one #GP, translated or not (ring 0 counts)
        mov cx, N
.cli:   cli
        loop .cli
        int 0FEh
.bad:   mov word [failed], 1
        int 0FEh

st8:    mov byte [bx], 0A5h
        ret

r3c:    mov ax, SEL_D3                  ; s_same's first: MAGIC through SS, SEL_D3
        mov ds, ax
        xor bx, bx
        mov cx, N
.l:     add bx, [ss:magic]
        loop .l
        cmp bx, (N * MAGIC) & 0FFFFh
        jne .bad
        int 0FCh
.bad:   mov word [failed], 1
        int 0FDh

r3d:    mov ax, SEL_D3                  ; ...and after V86 mode's loop through SS 0043h. Nothing pushed:
        mov ds, ax                      ; a stale SS would put it in low memory
        xor bx, bx
        mov cx, N
.l:     add bx, [ss:magic]
        loop .l
        cmp bx, (N * MAGIC) & 0FFFFh
        jne .bad
        cmp word [v86sum], (N * MAGIC) & 0FFFFh   ; V86 mode read its paragraph's word, not ring 3's
        je .bad
        cmp word [hops], 5
        jb .again
        mov word [cur], s_ok
        int 0FDh
.again: int 0FCh
.bad:   mov word [failed], 1
        int 0FDh

; --- V86 mode, IOPL 3 --------------------------------------------------------------------------------
v86a:   mov word [cur], s_v86ld         ; loads through B, mapped onto Z
        mov cx, N
.ld:    mov bx, [offs + P_B * 4]
        call ld8
        cmp al, 0C3h
        jne .bad
        loop .ld
        mov word [cur], s_user          ; stores into B, then one into ring 0's A: #PF 7 at that one
        mov dword [pf_hits], 0
        mov cx, N
.st:    mov bx, [offs + P_B * 4]
        call st8v
        loop .st
        mov bx, [offs + P_A * 4]
        call st8v
        cmp dword [pf_hits], 1
        jne .bad
        cmp dword [pf_err], 7
        jne .bad
        cmp byte [bx + 1], 5Ah
        jne .bad

        mov word [cur], s_count         ; trapped OUTs: the first 40 passes' span and the last 40's
        in al, 61h
        mov [port61], al
        or al, 1                        ; channel 2's gate on, the speaker off
        and al, ~2
        out 61h, al
        mov al, 0B4h                    ; channel 2, both bytes, mode 2, binary
        out 43h, al
        xor al, al
        out 42h, al
        out 42h, al
        mov cx, N
.o:     cmp cx, N
        jne .o1
        call pit
        mov [t0], ax
.o1:    cmp cx, N - 40
        jne .o2
        call pit
        mov [t1], ax
.o2:    cmp cx, 40
        jne .o3
        call pit
        mov [t2], ax
.o3:    call outv
        loop .o
        call pit
        mov [t3], ax
        mov al, [port61]
        out 61h, al
        mov ax, [t0]                    ; it counts down
        sub ax, [t1]
        mov bx, [t2]
        sub bx, [t3]
        cmp ax, 100                     ; 40 passes are hundreds of instructions
        jb .bad
        sub ax, bx
        jns .pos
        neg ax
.pos:   cmp ax, 20                      ; the spans differ by a few instructions; a step short at
        ja .bad                         ; each OUT would be 40 steps, ~48 ticks
        mov word [cur], s_same          ; 0043h ring 3's selector and V86 mode's paragraph in turn
        int 0FCh
.bad:   mov word [failed], 1
        int 0FDh

ld8:    mov al, [bx + 10h]
        ret
outv:   out 0E0h, al                    ; trapped: the monitor skips it
        ret
pit:    mov al, 80h                     ; channel 2 latched: AX its count
        out 43h, al
        in al, 42h
        mov ah, al
        in al, 42h
        xchg al, ah
        ret
st8v:   mov byte [bx + 1], 5Ah
        ret

v86c:   mov cx, N                       ; a hot loop through SS 2000h first, so a translated block
.a:     add bx, [ss:magic]              ; meets SS's next value afresh
        loop .a
        mov ax, SEL_D3                  ; the same value, a paragraph here: linear 430h + magic. IF is
        mov ss, ax                      ; clear and nothing is pushed: the stack is low memory now
        xor bx, bx
        mov cx, N
.l:     add bx, [ss:magic]
        loop .l
        int 0FCh                        ; onto ring 0's stack

v86d:   xor bx, bx                      ; DS 0010h as IRETD left it: linear 100h + magic
        mov cx, N
.l:     add bx, [magic]
        loop .l
        int 0FCh

pm16:   mov ax, SEL_D16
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
        cmp word [failed], 0
        jne .bad
        cmp word [cur], s_ok
        jne .bad
        mov ax, 4C00h
        int 21h
.bad:   cmp word [cur], s_count         ; the four PIT readings, for the failure's report
        jne .end
        mov si, t0
        mov cx, 4
.hex:   lodsw
        call hex16
        loop .hex
.end:   mov ax, 4C01h
        int 21h

hex16:  push cx                         ; AX in hex and a space
        mov bx, ax
        mov cx, 4
.d:     rol bx, 4
        mov dl, bl
        and dl, 0Fh
        add dl, '0'
        cmp dl, '9'
        jbe .p
        add dl, 7
.p:     mov ah, 2
        int 21h
        loop .d
        mov dl, ' '
        mov ah, 2
        int 21h
        pop cx
        ret

set_base:
        mov eax, [cs_lin]
set_lin:
        mov [si + 2], ax
        shr eax, 16
        mov [si + 4], al
        mov [si + 7], ah
        ret

gates:  dw 08h, irq, 8E00h
        dw 09h, irq, 8E00h
        dw 0Ah, irq, 8E00h
        dw 0Bh, irq, 8E00h
        dw 0Ch, irq, 8E00h
        dw 0Dh, gp, 8E00h
        dw 0Eh, pf, 8E00h
        dw 0Fh, irq, 8E00h
        dw 0FCh, hop, 0EE00h            ; DPL 3
        dw 0FDh, v86done, 0EE00h        ; DPL 3
        dw 0FEh, r3done, 0EE00h         ; DPL 3
        dw 0FFFFh

        align 8
gdt:    dq 0
        dw 0FFFFh, 0, 9A00h, 0040h      ; 08h: 32-bit code here
        dw 0FFFFh, 0, 9200h, 0040h      ; 10h: 32-bit data here (its stack)
        dw 0FFFFh, 0, 9A00h, 0000h      ; 18h: 16-bit code here
        dw 0FFFFh, 0, 9200h, 0000h      ; 20h: 16-bit data here, for real mode after
        dw 0FFFFh, 0, 9200h, 008Fh      ; 28h: flat data, 4 GiB
        dw tss_end - tss - 1, 0, 8900h, 0   ; 30h: a free 386 TSS
        dw 0FFFFh, 0, 0FA00h, 0000h     ; 38h: 16-bit code here, ring 3
        dw 0FFFFh, 0, 0F200h, 0000h     ; 40h: 16-bit data here, ring 3 (its stack)
        dw 000Fh, 0, 9200h, 0040h       ; 48h: 32-bit data, 16 bytes, moved
        dw 0FFFh, 0, 9A00h, 0000h       ; 50h: 16-bit code, page J
gdt_end:
        align 8
idt:    times 256 dq 0
idt_end:
tss:    times 104 db 0
iomap:  times 128 db 0
        db 0FFh
tss_end:
gdtr:   dw gdt_end - gdt - 1
        dd 0
idtr:   dw idt_end - idt - 1
        dd 0
old_idtr: dw 0
        dd 0
rm_far: dw rm, 0
rm_seg  dw 0
sp_save dw 0
cs_lin  dd 0
pf_fix  dd 0
pf_hits dd 0
pf_err  dd 0
pf_cr2  dd 0
n_cli   dd 0
hops    dd 0
v86sum  dw 0
magic   dw MAGIC
        align 4
bufa    dd 7, 0, 0, 0
bufb    dd 9, 0, 0, 0
t0      dw 0
t1      dw 0
t2      dw 0
t3      dw 0
port61  db 0
failed  dw 0
cur     dw 0
pages   times N_PAGES dd 0
offs    times N_PAGES dd 0
s_ok      db "PGJIT OK", 13, 10, "$"
s_pm      db "PGJIT: into protected mode", 13, 10, "$"
s_tag     db "PGJIT: two pages on one TLB entry", 13, 10, "$"
s_dirty   db "PGJIT: D set by a translated store", 13, 10, "$"
s_cross   db "PGJIT: a translated dword across two frames", 13, 10, "$"
s_chain   db "PGJIT: a jump into a page mapped elsewhere", 13, 10, "$"
s_invlpg  db "PGJIT: a call into a page INVLPG remapped", 13, 10, "$"
s_invlpg16 db "PGJIT: a 16-bit far call into a page INVLPG remapped", 13, 10, "$"
s_cr3_16  db "PGJIT: a 16-bit far call into a page a CR3 load remapped", 13, 10, "$"
s_alias   db "PGJIT: code changed through a second page", 13, 10, "$"
s_ring3   db "PGJIT: into ring 3", 13, 10, "$"
s_cli     db "PGJIT: CLI at ring 3 above IOPL", 13, 10, "$"
s_user3   db "PGJIT: a ring 3 store into ring 0's page", 13, 10, "$"
s_v86     db "PGJIT: into V86 mode", 13, 10, "$"
s_v86ld   db "PGJIT: V86 loads through a mapped page", 13, 10, "$"
s_user    db "PGJIT: a V86 store into ring 0's page", 13, 10, "$"
s_count   db "PGJIT: trapped OUTs counted alike", 13, 10, "$"
s_same    db "PGJIT: one value a ring 3 selector and a V86 paragraph", 13, 10, "$"
pagebuf:
