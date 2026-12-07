; rawpm.com -- a RAW SWITCH: a program's own protected mode with its own tables (cpu16.c's gpm, cpu16.h),
; as DOS/32A and PMODE/W run under HIMEM alone, for tools/hostchecks/dos16_hostcheck.py under
; `--manager himem`. Its GDT, LDT, IDT and TSS; into 32-bit code; LLDT, LTR and STR; LAR on a data
; descriptor; ES through the LDT; flat data writing this program's memory by its linear address; INT 30h
; through a 286 interrupt gate into 16-bit code and INT 31h through a 386 one, which clears IF; a #GP
; (a selector past the GDT's end) caught by its own handler with that selector as the error code and
; stepped over; IRQ 0 through its own IDT three times while it HLTs; then 16-bit code, 64 KiB
; descriptors and back to real mode, the vector table's IDTR again. Prints "RAWPM OK" and ends with 0,
; or names the step that failed and ends with 1.
        bits 16
        cpu 386
        org 0x100

%macro step 1
        mov word [cur], %1
%endmacro

SEL_C32 equ 08h
SEL_D32 equ 10h
SEL_C16 equ 18h
SEL_D16 equ 20h
SEL_FLAT equ 28h
SEL_LDT equ 30h
SEL_TSS equ 38h
SEL_L0 equ 04h | 0                      ; the LDT's first entry (TI set)
BAD_SEL equ 0F8h                        ; past the GDT's limit

start:  mov ah, 4Ah
        mov bx, 1000h
        int 21h
        mov [rm_far + 2], cs
        xor eax, eax
        mov ax, cs
        shl eax, 4
        mov [cs_lin], eax
        mov si, gdt + SEL_C32           ; every descriptor over this segment gets its base
        call set_base
        mov si, gdt + SEL_D32
        call set_base
        mov si, gdt + SEL_C16
        call set_base
        mov si, gdt + SEL_D16
        call set_base
        mov si, ldt
        call set_base
        mov eax, [cs_lin]
        add eax, ldt                    ; the LDT and the TSS: their own bases
        mov si, gdt + SEL_LDT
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
        mov dx, s_pm
        mov [cur], dx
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
        mov eax, cr0                    ; PE set, as the program reads it
        test al, 1
        jz fail32

        mov word [cur], s_tables        ; LLDT, LTR, STR; ES through the LDT; LAR
        mov ax, SEL_LDT
        lldt ax
        mov ax, SEL_TSS
        ltr ax
        str ax
        cmp ax, SEL_TSS
        jne fail32
        mov ax, SEL_L0
        mov es, ax
        cmp dword [es:magic], 0C0FFEE01h
        jne fail32
        lar eax, [lar_sel]
        jnz fail32
        cmp ah, 92h                     ; present, data, writable
        jne fail32

        mov word [cur], s_flat          ; flat data: this program's memory by its linear address
        mov ax, SEL_FLAT
        mov es, ax
        mov ebx, [cs_lin]
        mov dword [es:ebx + flat_var], 600DF1A7h
        cmp dword [flat_var], 600DF1A7h
        jne fail32

        mov word [cur], s_gates         ; a 286 gate into 16-bit code, a 386 one that clears IF
        int 30h
        cmp word [soft16], 1
        jne fail32
        sti
        int 31h
        cli
        cmp dword [if_seen], 0          ; IF read inside: clear
        jne fail32
        cmp dword [soft32], 1
        jne fail32

        mov word [cur], s_gp            ; a selector past the GDT: #GP, its handler's error code
        mov ax, BAD_SEL
        mov fs, ax                      ; 8E E0: the handler steps 2 bytes on
        cmp dword [gp_err], BAD_SEL
        jne fail32
        cmp dword [gp_hits], 1
        jne fail32

        mov word [cur], s_irq           ; IRQ 0 through this IDT, while it waits
        mov dword [ticks], 0
        sti
.wait:  hlt
        cmp dword [ticks], 3
        jb .wait
        cli

        mov word [cur], s_ok
        jmp SEL_C16:pm16
fail32: cli
        jmp SEL_C16:pm16

; IRQ 0 (vector 08h, where the BIOS left the master PIC): counted, EOI.
irq0:   push eax
        inc dword [ticks]
        mov al, 20h
        out 20h, al
        pop eax
        iretd

; #GP: the error code kept, the faulting MOV (2 bytes) stepped over.
gp32:   pop dword [gp_err]
        inc dword [gp_hits]
        add dword [esp], 2
        iretd

; INT 31h through a 386 interrupt gate: IF as the handler finds it.
soft31: pushfd
        pop eax
        and eax, 200h
        mov [if_seen], eax
        inc dword [soft32]
        iretd

        bits 16
; INT 30h through a 286 interrupt gate: a 16-bit frame, a 16-bit IRET.
soft30: inc word [soft16]
        iret

pm16:   mov ax, SEL_D16                 ; 64 KiB, 16-bit, before PE goes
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
        dw 0FFFFh, 0, 9200h, 008Fh      ; 28h: flat data, 4 GiB
        dw ldt_end - ldt - 1, 0, 8200h, 0   ; 30h: the LDT
        dw tss_end - tss - 1, 0, 8900h, 0   ; 38h: a free 386 TSS
gdt_end:
ldt:    dw 0FFFFh, 0, 9200h, 0000h      ; LDT 0: data here
ldt_end:
idt:    times 8 dq 0
        dw irq0, SEL_C32, 8E00h, 0      ; 08h: IRQ 0, a 386 interrupt gate
        times 4 dq 0
        dw gp32, SEL_C32, 8F00h, 0      ; 0Dh: #GP, a 386 trap gate
        times 34 dq 0
        dw soft30, SEL_C16, 8600h, 0    ; 30h: a 286 interrupt gate
        dw soft31, SEL_C32, 8E00h, 0    ; 31h: a 386 interrupt gate
idt_end:
tss:    times 104 db 0
tss_end:
gdtr:   dw gdt_end - gdt - 1
        dd 0
idtr:   dw idt_end - idt - 1
        dd 0
old_idtr: dw 0
        dd 0
rm_far: dw rm, 0
lar_sel dw SEL_D16
sp_save dw 0
cs_lin  dd 0
magic   dd 0C0FFEE01h
flat_var dd 0
ticks   dd 0
gp_err  dd 0
gp_hits dd 0
if_seen dd 1
soft32  dd 0
soft16  dw 0
cur     dw 0
s_ok     db "RAWPM OK", 13, 10, "$"
s_pm     db "RAWPM: into protected mode", 13, 10, "$"
s_tables db "RAWPM: LDT, TSS, LAR", 13, 10, "$"
s_flat   db "RAWPM: flat data", 13, 10, "$"
s_gates  db "RAWPM: interrupt gates", 13, 10, "$"
s_gp     db "RAWPM: #GP through its IDT", 13, 10, "$"
s_irq    db "RAWPM: IRQ 0 through its IDT", 13, 10, "$"
