; pgmon.com -- PAGING, as EMM386 and Windows 3.11's enhanced mode use it (cpu16.c's "paging", cpu16.h's
; `pg`), for tools/hostchecks/dos16_hostcheck.py under `--manager himem`. Its own GDT, IDT, 386 TSS,
; one page directory and one table mapping the first 4 MiB to themselves, then pages changed under it:
;
; a page made not present is #PF with CR2 its address and error code 2 (a write at ring 0), the
; handler maps it and the store runs again -- after a CR3 load, which must empty the TLB of the
; translation the page had; A set by a read (the directory's entry's too), D only by a write; a dword stored across into a page
; mapped elsewhere lands half in each frame and reads back whole; REP MOVSB into a page not present
; faults half-way and goes on from there with ECX, ESI and EDI where it stopped; code called through
; a page mapped elsewhere runs the frame's bytes, not the ones at its own address; a load into its own
; index register, an ADC and an XADD that fault run again on the registers and flags they started with.
;
; Then V86 mode at IOPL 3, still paging: INT 10h sets mode 3 while only one of the text memory's pages
; is ever present, the last one taken away to lend the next, as WIN386's display device does for a
; windowed box -- the set must finish and the screen be blank; a store into a ring-0 page is #PF 7 (present, write, user);
; DOS's INT 21h 09h prints a string from a page mapped onto another frame, and 3Fh reads 8 bytes of
; this program's own file across into it -- DOS reaches the program's buffers through its page
; tables -- then into a page not present and clean: #PF 6 on DOS's own call, CR2 the buffer, the read
; done once the handler has mapped it and D set by it -- and EXEC starts CHILD.COM there, which must keep the monitor's IOPL 3 (its INT 21h
; through the IDT) and end with 42. Last, page 0 mapped onto a copy, as WIN386 gives each virtual machine
; its own: a key and shift states put in the copy's BDA are what INT 16h 01h, 00h and 02h answer, and
; with page 0 back none of it is in the first. Back to real mode; prints "PGMON OK" and ends with 0, or names the step that failed with 1.
        bits 16
        cpu 386
        org 0x100

SEL_C32 equ 08h
SEL_D32 equ 10h
SEL_C16 equ 18h
SEL_D16 equ 20h
SEL_FLAT equ 28h
SEL_TSS equ 30h
STACK0 equ 0FFF0h                       ; ring 0's stack top (the TSS's ESP0)
STACKV equ 0FC00h                       ; V86 mode's

; The pages, from the first 4 KiB boundary past the program, each a dword of `pages`.
P_PD equ 0                              ; the page directory
P_PT equ 1                              ; its one table: the first 4 MiB
P_TA equ 2                              ; a page made not present, then the left of a crossing
P_TB equ 3                              ; ...its right, mapped onto TF
P_TD equ 4                              ; REP MOVSB's first page
P_TC equ 5                              ; ...its second, not present
P_TE equ 6                              ; ring 0's alone
P_TF equ 7                              ; the frame TB and TG are mapped onto
P_TG equ 8                              ; DOS's string
P_TH equ 9                              ; code, mapped onto TI
P_TI equ 10
P_TK equ 11                             ; page 0's copy, a virtual machine's own (INT FCh)
N_PAGES equ 12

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

        mov word [cur], s_tables        ; the directory's first entry, a table mapping 4 MiB to itself
        mov edi, [pages + P_PD * 4]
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
        mov eax, cr0
        test eax, eax
        jns fail

        mov word [cur], s_np            ; a page not present: #PF 2 at the store, the store again after
        mov eax, [pages + P_TA * 4]
        mov dword [es:eax], 0           ; in the TLB: the CR3 load below must take it out
        call pte_of
        and dword [es:ebx], ~1
        call flush
        mov dword [pf_fix], 1
        mov dword [pf_hits], 0
        mov eax, [pages + P_TA * 4]
        mov dword [es:eax + 10h], 5A5A5A5Ah
        cmp dword [pf_hits], 1
        jne fail
        add eax, 10h
        cmp [pf_cr2], eax
        jne fail
        cmp dword [pf_err], 2
        jne fail
        cmp dword [es:eax], 5A5A5A5Ah
        jne fail

        mov word [cur], s_ad            ; A from a read, D only from a write; the directory's A
        mov edx, [pages + P_PD * 4]
        test byte [es:edx], 20h
        jz fail
        mov eax, [pages + P_TB * 4]
        call pte_of
        and dword [es:ebx], ~60h
        call flush
        mov ecx, [es:eax]
        test byte [es:ebx], 20h
        jz fail
        test byte [es:ebx], 40h
        jnz fail
        mov [es:eax], ecx
        test byte [es:ebx], 40h
        jz fail

        mov word [cur], s_cross         ; TB onto TF: a dword across TA and TB lands in TA and TF
        mov eax, [pages + P_TB * 4]
        call pte_of
        mov ecx, [pages + P_TF * 4]
        or ecx, 7
        mov [es:ebx], ecx
        call flush
        mov edx, [pages + P_TF * 4]
        mov dword [es:edx], 0
        mov eax, [pages + P_TA * 4]
        mov dword [es:eax + 0FFEh], 11223344h
        cmp word [es:eax + 0FFEh], 3344h
        jne fail
        cmp word [es:edx], 1122h
        jne fail
        cmp dword [es:eax + 0FFEh], 11223344h
        jne fail

        mov word [cur], s_movs          ; REP MOVSB faulting half-way, from TA into TD and on into TC
        mov edi, [pages + P_TA * 4]
        xor ecx, ecx
.fill:  mov [es:edi + ecx], cl
        inc ecx
        cmp ecx, 200h
        jb .fill
        mov eax, [pages + P_TC * 4]
        call pte_of
        and dword [es:ebx], ~1
        call flush
        mov dword [pf_hits], 0
        mov esi, [pages + P_TA * 4]
        mov edi, [pages + P_TC * 4]
        sub edi, 100h
        mov ecx, 200h
        push ds
        mov ax, SEL_FLAT
        mov ds, ax
        cld
        rep movsb
        pop ds
        cmp dword [pf_hits], 1
        jne fail
        test ecx, ecx
        jnz fail
        mov eax, [pages + P_TA * 4]
        add eax, 200h
        cmp esi, eax
        jne fail
        mov eax, [pages + P_TC * 4]
        add eax, 100h
        cmp edi, eax
        jne fail
        mov esi, [pages + P_TA * 4]
        mov edi, [pages + P_TC * 4]
        sub edi, 100h
        mov ecx, 200h
        push ds
        mov ax, SEL_FLAT
        mov ds, ax
        repe cmpsb
        pop ds
        jne fail

        mov word [cur], s_code          ; TH onto TI: a call to TH runs TI's bytes
        mov edi, [pages + P_TH * 4]
        mov dword [es:edi], 000BADB8h   ; mov eax, 0BADh / ret, at TH itself
        mov word [es:edi + 4], 0C300h
        mov edi, [pages + P_TI * 4]
        mov dword [es:edi], 345678B8h   ; mov eax, 12345678h / ret, at TI
        mov word [es:edi + 4], 0C312h
        mov eax, [pages + P_TH * 4]
        call pte_of
        mov ecx, [pages + P_TI * 4]
        or ecx, 7
        mov [es:ebx], ecx
        call flush
        mov ecx, [offs + P_TH * 4]
        call ecx
        cmp eax, 12345678h
        jne fail

        mov word [cur], s_undo          ; the register that indexes a load is its destination: the load
        mov dword [pf_fix], 1           ; again after #PF from the same address
        mov dword [pf_hits], 0
        mov eax, [pages + P_TA * 4]
        mov dword [es:eax + 20h], 12345678h
        call absent
        mov eax, [es:eax + 20h]
        cmp eax, 12345678h
        jne fail
        cmp dword [pf_hits], 1
        jne fail

        mov word [cur], s_v86           ; set up V86 mode's pages: TE ring 0's, read-only; TG onto TF,
        mov eax, [pages + P_TE * 4]     ; where DOS's string is, TG's own bytes all '$'
        call pte_of
        and dword [es:ebx], ~6
        mov edi, [pages + P_TG * 4]
        mov al, '$'
        mov ecx, 1000h
        rep stosb
        mov edi, [pages + P_TF * 4]
        mov esi, s_mapped
.copy:  lodsb
        stosb
        cmp al, '$'
        jne .copy
        mov eax, [pages + P_TG * 4]
        call pte_of
        mov ecx, [pages + P_TF * 4]
        or ecx, 7
        mov [es:ebx], ecx
        mov eax, [pages + P_TD * 4]     ; TD and TC the program's to read, not to write
        mov dword [es:eax], 5
        call pte_of
        and dword [es:ebx], ~2
        mov eax, [pages + P_TC * 4]
        mov dword [es:eax], 7
        call pte_of
        and dword [es:ebx], ~2
        call flush
        mov dword [pf_fix], 6
        mov dword [pf_hits], 0
        movzx eax, word [rm_seg]        ; IRETD with VM set: V86 mode, IOPL 3, IF set
        push dword 0                    ; GS
        push dword 0                    ; FS
        push eax                        ; DS
        push eax                        ; ES
        push eax                        ; SS
        push dword STACKV
        push dword 23202h
        push eax                        ; CS
        push dword v86a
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
        cmp dword [pf_hits], 200        ; no step takes so many: one that never gets on
        ja fail
        cmp byte [pf_lend], 0           ; one page lent at a time: the last one goes
        je .kept
        xchg ebx, [pf_lent]
        test ebx, ebx
        jz .kept
        and dword [es:ebx], ~1
.kept:
        call flush
        popad
        pop es
        pop ds
        add esp, 4
        iretd

pte_of: mov ebx, eax                    ; EAX's page table entry, as a flat address in EBX
        shr ebx, 12
        shl ebx, 2
        add ebx, [pages + P_PT * 4]
        ret

absent: push ebx                        ; EAX's page not present any more
        call pte_of
        and dword [es:ebx], ~1
        pop ebx
flush:  push eax
        mov eax, cr3
        mov cr3, eax
        pop eax
        ret

; IRQs 0-7 (vectors 08h-0Fh, #GP's 0Dh and #PF's 0Eh aside): reflected into V86 mode's vector table.
%macro irq 1
irq%1:  push dword %1
        jmp irq_common
%endmacro
        irq 08h
        irq 09h
        irq 0Ah
        irq 0Bh
        irq 0Ch
        irq 0Fh
irq_common:
        test dword [esp + 12], 20000h
        jnz v86irq
        push eax
        mov al, 20h
        out 20h, al
        pop eax
        add esp, 4
        iretd

; The monitor. Frame, EBP at the saved EBP: [ebp+4] the error code or vector, +8 EIP, +12 CS,
; +16 EFLAGS, +20 ESP, +24 SS. ES is flat.
v86irq: push ebp
        mov ebp, esp
        pushad
        mov ax, SEL_D32
        mov ds, ax
        mov ax, SEL_FLAT
        mov es, ax
        movzx ebx, byte [ebp + 4]
        movzx edx, word [ebp + 8]
        call reflect
        jmp v86_out

gp:     test dword [esp + 12], 20000h   ; only V86 mode's INT n through the IDT is expected
        jz fail
        push ebp
        mov ebp, esp
        pushad
        mov ax, SEL_D32
        mov ds, ax
        mov ax, SEL_FLAT
        mov es, ax
        mov eax, [ebp + 4]
        test al, 2
        jz fail
        shr eax, 3
        mov ebx, eax
        movzx edx, word [ebp + 8]
        add edx, 2
        call reflect
v86_out:
        popad
        pop ebp
        add esp, 4
        iretd

; EBX the vector, EDX the return IP: INT n as real mode takes it, onto V86 mode's stack.
reflect:
        mov eax, [ebp + 16]
        call vpush
        mov ax, [ebp + 12]
        call vpush
        mov ax, dx
        call vpush
        and dword [ebp + 16], ~300h     ; IF, TF
        movzx eax, word [es:ebx * 4]
        mov [ebp + 8], eax
        movzx eax, word [es:ebx * 4 + 2]
        mov [ebp + 12], eax
        ret

vpush:  sub word [ebp + 20], 2
        movzx edi, word [ebp + 24]
        shl edi, 4
        movzx ecx, word [ebp + 20]
        add edi, ecx
        mov [es:edi], ax
        ret

; INT FCh from V86 mode through a DPL 3 gate: page 0 onto TK with its bytes copied, or back onto itself
; with TK's copied home -- a virtual machine's own vector table and BDA, as WIN386 maps them.
swap0:  push ds
        push es
        pushad
        mov ax, SEL_D32
        mov ds, ax
        xor eax, eax
        call pte_of
        mov edx, [pages + P_TK * 4]
        mov ax, SEL_FLAT
        mov ds, ax
        mov es, ax
        cld
        mov ecx, 400h
        test dword [ebx], ~0FFFh
        jnz .back
        xor esi, esi                    ; onto TK: frame 0's bytes copied while linear 0 still shows them
        mov edi, edx
        rep movsd
        or edx, 7
        mov [ebx], edx
        call flush
        jmp .done
.back:  mov dword [ebx], 7              ; back: frame 0 under linear 0 again, then TK's bytes into it
        call flush
        mov esi, edx
        xor edi, edi
        rep movsd
.done:  popad
        pop es
        pop ds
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

; --- V86 mode ----------------------------------------------------------------------------------------
        bits 16
v86a:
        mov word [cur], s_lend          ; text memory's eight pages, one of them lent at a time
        mov ax, 0B800h
        mov es, ax
        mov word [es:0], 0741h
        mov word [es:7FFEh], 0741h
        mov bx, [offs + P_PT * 4]
        mov cx, 8
.away:  and dword [bx + 0B8h * 4], ~1
        add bx, 4
        loop .away
        int 0FCh                        ; twice: both empty the TLB, page 0 as it was after
        int 0FCh
        mov dword [pf_fix], 1
        mov dword [pf_hits], 0
        mov byte [pf_lend], 1
        mov ax, 3
        int 10h
        cmp dword [pf_hits], 8
        jb .bad
        cmp word [es:0], 0720h
        jne .bad
        cmp word [es:7FFEh], 0720h
        jne .bad
        mov byte [pf_lend], 0           ; all eight back
        mov bx, [offs + P_PT * 4]
        mov cx, 8
.home:  or dword [bx + 0B8h * 4], 1
        add bx, 4
        loop .home
        int 0FCh
        int 0FCh
        push ds
        pop es
        mov dword [pf_fix], 6
        mov dword [pf_hits], 0

        mov word [cur], s_user          ; a store into ring 0's read-only page: #PF 7
        mov bx, [offs + P_TE * 4]
        mov byte [bx], 1
        cmp dword [pf_hits], 1
        jne .bad
        cmp dword [pf_err], 7
        jne .bad
        cmp byte [bx], 1
        jne .bad

        mov word [cur], s_rmw           ; a read-only page: read, then #PF 7 at the write; ADC's carry
        mov dword [pf_hits], 0          ; and XADD's register are those they started with
        mov bx, [offs + P_TD * 4]
        stc
        adc dword [bx], 0
        cmp dword [bx], 6
        jne .bad
        mov bx, [offs + P_TC * 4]
        mov edx, 100h
        cpu 486
        xadd [bx], edx
        cpu 386
        cmp edx, 7
        jne .bad
        cmp dword [bx], 107h
        jne .bad
        cmp dword [pf_hits], 2
        jne .bad

        mov word [cur], s_dosmap        ; DOS's string through the page tables
        mov dx, [offs + P_TG * 4]
        mov ah, 9
        int 21h

        mov word [cur], s_dosread       ; 8 bytes of PGMON.COM read across TA's end into TB, onto TF
        mov dx, fname
        mov ax, 3D00h
        int 21h
        jc .bad
        mov bx, ax
        mov dx, [offs + P_TA * 4]
        add dx, 0FFCh
        mov cx, 8
        mov ah, 3Fh
        int 21h
        jc .bad
        cmp ax, 8
        jne .bad
        mov ah, 3Eh
        int 21h
        mov si, [offs + P_TA * 4]
        mov eax, [si + 0FFCh]
        cmp eax, [100h]
        jne .bad
        mov si, [offs + P_TF * 4]
        mov eax, [si]
        cmp eax, [104h]
        jne .bad

        mov word [cur], s_dospf         ; DOS's read into a page not present (TI's, never touched, D
        mov eax, [pages + P_TI * 4]     ; clear): #PF 6 on the host call with CR2 the buffer's byte,
        shr eax, 12                     ; the read done once after the page is in, D set by it
        shl eax, 2
        add eax, [offs + P_PT * 4]
        mov di, ax
        and dword [di], ~41h
        mov dword [pf_fix], 1
        mov dword [pf_hits], 0
        mov dx, fname
        mov ax, 3D00h
        int 21h
        jc .bad
        mov bx, ax
        mov dx, [offs + P_TI * 4]
        add dx, 10h
        mov cx, 8
        mov ah, 3Fh
        int 21h
        jc .bad
        cmp ax, 8
        jne .bad
        mov dx, [offs + P_TI * 4]       ; the next 4: at 8, not 16 -- the call ran once
        add dx, 20h
        mov cx, 4
        mov ah, 3Fh
        int 21h
        jc .bad
        mov ah, 3Eh
        int 21h
        cmp dword [pf_hits], 1
        jne .bad
        cmp dword [pf_err], 6
        jne .bad
        mov eax, [pages + P_TI * 4]
        add eax, 10h
        cmp [pf_cr2], eax
        jne .bad
        test dword [di], 40h
        jz .bad
        mov si, [offs + P_TI * 4]
        mov eax, [si + 10h]
        cmp eax, [100h]
        jne .bad
        mov eax, [si + 14h]
        cmp eax, [104h]
        jne .bad
        mov eax, [si + 20h]
        cmp eax, [108h]
        jne .bad

        mov word [cur], s_exec          ; DOS starts a child in V86 mode at the monitor's IOPL 3: its
        mov [pblock + 4], cs            ; INT 21h reaches DOS through the IDT, as ours did
        mov [pblock + 8], cs
        mov [pblock + 12], cs
        mov dx, cname
        mov bx, pblock
        mov ax, 4B00h
        int 21h
        jc .bad
        mov ah, 4Dh
        int 21h
        cmp al, 42
        jne .bad

        mov word [cur], s_kbd           ; the BIOS's keyboard in this machine's own page 0
        int 0FCh
        push ds
        push word 40h
        pop ds
        mov bx, [1Ch]                   ; 'c' at the buffer's tail, as INT 09h stores it
        mov word [bx], 2E63h
        add bx, 2
        cmp bx, [82h]
        jb .tail
        mov bx, [80h]
.tail:  mov [1Ch], bx
        mov cl, [17h]
        mov byte [17h], 60h             ; Num Lock and Caps Lock
        pop ds
        mov ah, 1
        int 16h
        jz .kbad
        cmp ax, 2E63h
        jne .kbad
        mov ah, 0
        int 16h
        cmp ax, 2E63h
        jne .kbad
        mov ah, 2
        int 16h
        cmp al, 60h
        jne .kbad
        push ds
        push word 40h
        pop ds
        mov [17h], cl
        pop ds
        int 0FCh                        ; page 0 back: its buffer still empty
        mov ah, 1
        int 16h
        jnz .bad
        mov word [cur], s_ok
        int 0FDh
.kbad:  int 0FCh
        jmp .bad
.bad:   mov word [failed], 1
        int 0FDh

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
.bad:   mov ax, 4C01h
        int 21h

set_base:
        mov eax, [cs_lin]
set_lin:
        mov [si + 2], ax
        shr eax, 16
        mov [si + 4], al
        mov [si + 7], ah
        ret

gates:  dw 08h, irq08h, 8E00h
        dw 09h, irq09h, 8E00h
        dw 0Ah, irq0Ah, 8E00h
        dw 0Bh, irq0Bh, 8E00h
        dw 0Ch, irq0Ch, 8E00h
        dw 0Dh, gp, 8E00h
        dw 0Eh, pf, 8E00h
        dw 0Fh, irq0Fh, 8E00h
        dw 0FCh, swap0, 0EE00h          ; DPL 3
        dw 0FDh, v86done, 0EE00h        ; DPL 3
        dw 0FFFFh

        align 8
gdt:    dq 0
        dw 0FFFFh, 0, 9A00h, 0040h      ; 08h: 32-bit code here
        dw 0FFFFh, 0, 9200h, 0040h      ; 10h: 32-bit data here (its stack)
        dw 0FFFFh, 0, 9A00h, 0000h      ; 18h: 16-bit code here
        dw 0FFFFh, 0, 9200h, 0000h      ; 20h: 16-bit data here, for real mode after
        dw 0FFFFh, 0, 9200h, 008Fh      ; 28h: flat data, 4 GiB
        dw tss_end - tss - 1, 0, 8900h, 0   ; 30h: a free 386 TSS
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
pf_lent dd 0                            ; the page table entry lent last
pf_lend db 0
failed  dw 0
cur     dw 0
pages   times N_PAGES dd 0
offs    times N_PAGES dd 0
fname   db "PGMON.COM", 0
cname   db "CHILD.COM", 0
ctail   db 4, " V86", 13
pblock  dw 0, ctail, 0, 5Ch, 0, 6Ch, 0  ; EXEC's: the environment copied, the tail, the two FCBs
s_ok      db "PGMON OK", 13, 10, "$"
s_pm      db "PGMON: into protected mode", 13, 10, "$"
s_tables  db "PGMON: paging on", 13, 10, "$"
s_np      db "PGMON: a page not present", 13, 10, "$"
s_ad      db "PGMON: the accessed and dirty bits", 13, 10, "$"
s_cross   db "PGMON: a dword across two frames", 13, 10, "$"
s_movs    db "PGMON: REP MOVSB restarted by a page fault", 13, 10, "$"
s_code    db "PGMON: code through a mapped page", 13, 10, "$"
s_undo    db "PGMON: a load into its own index, run again after a page fault", 13, 10, "$"
s_rmw     db "PGMON: ADC and XADD run again after a page fault", 13, 10, "$"
s_lend    db "PGMON: a mode set with one page of text memory lent at a time", 13, 10, "$"
s_v86     db "PGMON: into V86 mode", 13, 10, "$"
s_user    db "PGMON: a store into ring 0's page", 13, 10, "$"
s_dosmap  db "PGMON: DOS's string through the page tables", 13, 10, "$"
s_dosread db "PGMON: DOS's read through the page tables", 13, 10, "$"
s_dospf   db "PGMON: DOS's read into a page not present", 13, 10, "$"
s_exec    db "PGMON: a child started from V86 mode", 13, 10, "$"
s_kbd     db "PGMON: the BIOS's keyboard in the machine's own page 0", 13, 10, "$"
s_mapped  db "PGMON: hello through a mapped page", 13, 10, "$"
pagebuf:
