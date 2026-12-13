; v86mon.com -- a V86 MONITOR and RING 3, the 386 protection Windows 3.11's enhanced mode and EMM386
; are built on (cpu16.c's gpm and vm, cpu16.h), for tools/hostchecks/dos16_hostcheck.py under
; `--manager himem`. Its own GDT, IDT and 386 TSS (ring 0's stack, an I/O bitmap refusing port E0h).
;
; RING 3, entered by IRETD outward: the ring-0 DS it left is null there; a DPL 0 data selector is #GP
; with that selector, caught at ring 0 on the TSS's stack with ring 3's CS, SS and ESP in the frame;
; CLI is #GP(0) above IOPL; IN from port 61h passes the bitmap and from E0h is #GP(0); INT through a DPL 0
; gate is #GP(vector*8+2); a far CALL through a call gate reaches ring 0 with its two parameters copied
; and ring 3's SS:ESP saved, and RETF 8 comes back with both stacks' parameters released and the ring-0
; DS it loaded made null; INT through a DPL 3 gate returns to ring 0.
;
; V86 MODE, entered by IRETD with VM set, IOPL 0: INT 21h (a #GP the monitor reflects through the vector
; table into DOS), CLI, STI, PUSHF, POPF and IRET all trapped and emulated with a virtual IF; IN from
; port E0h trapped and answered 5Ah by the monitor; INT 10h's mode set making its sequencer writes with
; the guest's own OUTs, each of the six to 3C5h trapped by the bitmap as WIN386's VGA driver traps them; IRQ 0 through the IDT reflected into the BIOS's
; INT 08h until three ticks pass, in a loop whose every CLI and STI must trap; then IOPL 3, where INT 21h
; through its DPL 0 gate is #GP(10Ah) and CLI and STI no longer trap; INT FDh through a DPL 3 gate leaves
; V86 mode with VM in the pushed EFLAGS, V86's DS on the ring-0 stack and the segment registers null.
; Back to real mode; prints "V86MON OK" and ends with 0, or names the step that failed and ends with 1.
; With any command tail it ends with INT 21h 4Ch from V86 mode after its first line, the monitor still
; running: DOS must take the CPU back to real mode with the program's memory.
        bits 16
        cpu 386
        org 0x100

SEL_C32 equ 08h
SEL_D32 equ 10h
SEL_C16 equ 18h
SEL_D16 equ 20h
SEL_FLAT equ 28h
SEL_TSS equ 30h
SEL_C3 equ 38h | 3
SEL_D3 equ 40h | 3
SEL_GATE equ 48h | 3
STACK0 equ 0F000h                       ; ring 0's stack top (the TSS's ESP0)
STACK3 equ 0E000h                       ; ring 3's
STACKV equ 0D000h                       ; V86 mode's

start:  mov ah, 4Ah
        mov bx, 1000h
        int 21h
        mov [rm_far + 2], cs
        mov [rm_seg], cs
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
        mov si, gdt + (SEL_C3 & 0F8h)
        call set_base
        mov si, gdt + (SEL_D3 & 0F8h)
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
        mov si, gates                   ; the IDT's gates, all into 32-bit ring-0 code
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
        mov dword [tss + 4], STACK0     ; ESP0, SS0, the I/O bitmap's offset; port E0h refused
        mov word [tss + 8], SEL_D32
        mov word [tss + 66h], iomap - tss
        or byte [iomap + 0E0h / 8], 1 << (0E0h & 7)
        or byte [iomap + 3C5h / 8], 1 << (3C5h & 7)     ; the sequencer's data, as WIN386's VGA driver traps it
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
        mov esp, STACK0
        mov ax, SEL_TSS
        ltr ax

        mov word [cur], s_ring3         ; IRETD outward into ring 3, IOPL 0, IF clear
        push dword SEL_D3
        push dword STACK3
        push dword 0002h
        push dword SEL_C3
        push dword ring3
        iretd

; --- ring 3 ---------------------------------------------------------------------------------------
ring3:  mov bp, ds                      ; IRET outward took the ring-0 DS away
        mov ax, SEL_D3
        mov ds, ax
        mov es, ax
        test bp, bp
        jnz r3_back
        mov ax, cs
        cmp ax, SEL_C3
        jne r3_back
        mov ax, ss
        cmp ax, SEL_D3
        jne r3_back

        mov word [cur], s_dpl           ; a ring-0 data segment: #GP with its selector, on ring 0's stack
        mov byte [skip], 2
        mov ax, SEL_D32
        mov fs, ax                      ; 8E E0
        cmp dword [gp_err], SEL_D32
        jne r3_back
        cmp dword [gp_cs], SEL_C3
        jne r3_back
        cmp dword [gp_ss], SEL_D3
        jne r3_back
        cmp dword [gp_esp], STACK3
        jne r3_back

        mov word [cur], s_cli           ; CLI above IOPL
        mov byte [skip], 1
        mov dword [gp_err], -1
        mov esi, [gp_hits]
        cli
        inc esi
        cmp esi, [gp_hits]
        jne r3_back
        cmp dword [gp_err], 0
        jne r3_back

        mov word [cur], s_ports         ; the I/O bitmap: 61h passes, E0h is #GP(0)
        in al, 61h
        cmp esi, [gp_hits]
        jne r3_back
        mov byte [skip], 2
        mov dword [gp_err], -1
        in al, 0E0h
        inc esi
        cmp esi, [gp_hits]
        jne r3_back
        cmp dword [gp_err], 0
        jne r3_back

        mov word [cur], s_intdpl        ; INT through a DPL 0 gate
        mov byte [skip], 2
        int 0FBh
        cmp dword [gp_err], 0FBh * 8 + 2
        jne r3_back
        cmp dword [never_hits], 0
        jne r3_back

        mov word [cur], s_gate          ; a call gate into ring 0 and RETF 8 back out
        push dword 1234h
        push dword 4321h
        mov esi, esp
        call SEL_GATE:0
        mov bx, ds                      ; the ring-0 DS gate0 loaded: null now
        mov cx, SEL_D3
        mov ds, cx
        test bx, bx
        jnz r3_back
        add esi, 8
        cmp esp, esi
        jne r3_back
        cmp eax, 5555h
        jne r3_back
        cmp dword [gate_ok], 1
        jne r3_back
        mov word [cur], s_back
r3_back:
        int 0FCh                        ; a DPL 3 gate: back to ring 0

; Through the call gate, at ring 0 on the TSS's stack: EIP, CS, the two parameters, ring 3's ESP and SS.
gate0:  mov ax, SEL_D32
        mov ds, ax                      ; a ring-0 data segment, which RETF outward must take away
        mov ax, cs
        test ax, 3
        jnz .ret
        cmp dword [esp + 4], SEL_C3
        jne .ret
        cmp [esp + 16], esi             ; ring 3's ESP after its pushes
        jne .ret
        cmp dword [esp + 20], SEL_D3
        jne .ret
        mov eax, [esp + 8]
        cmp eax, 4321h                  ; the last pushed, lowest
        jne .ret
        add eax, [esp + 12]
        mov dword [gate_ok], 1
.ret:   retf 8

; INT FCh from ring 3 (a DPL 3 gate): its frame checked and dropped, ring 0 goes on into V86 mode.
back3:  mov ax, SEL_D32
        mov ds, ax
        mov es, ax
        cmp dword [esp + 4], SEL_C3
        jne teardown
        cmp dword [esp + 16], SEL_D3
        jne teardown
        cmp word [cur], s_back
        jne teardown
        mov esp, STACK0

        mov word [cur], s_v86           ; IRETD with VM set: V86 mode, IOPL 0, IF set
        mov byte [vif], 1
        movzx eax, word [rm_seg]
        push dword 0                    ; GS
        push dword 0                    ; FS
        push eax                        ; DS
        push eax                        ; ES
        push eax                        ; SS
        push dword STACKV
        push dword 20202h
        push eax                        ; CS
        push dword v86a
        iretd

; INT FBh's gate (DPL 0): ring 3 must never get here.
never:  push ds
        push eax
        mov ax, SEL_D32
        mov ds, ax
        inc dword [never_hits]
        pop eax
        pop ds
        iretd

; #GP: from V86 mode, the monitor's; from ring 3, the error code and frame kept, the instruction skipped.
gp:     test dword [esp + 12], 20000h
        jnz v86gp
        push ds
        push eax
        mov ax, SEL_D32
        mov ds, ax
        mov eax, [esp + 8]
        mov [gp_err], eax
        mov eax, [esp + 16]
        mov [gp_cs], eax
        mov eax, [esp + 24]
        mov [gp_esp], eax
        mov eax, [esp + 28]
        mov [gp_ss], eax
        inc dword [gp_hits]
        movzx eax, byte [skip]
        add [esp + 12], eax
        pop eax
        pop ds
        add esp, 4
        iretd

; IRQs 0-7 (vectors 08h-0Fh, the BIOS's, #GP's 0Dh aside): reflected into V86 mode's vector table.
%macro irq 1
irq%1:  push dword %1
        jmp irq_common
%endmacro
        irq 08h
        irq 09h
        irq 0Ah
        irq 0Bh
        irq 0Ch
        irq 0Eh
        irq 0Fh
irq_common:
        test dword [esp + 12], 20000h
        jnz v86irq
        push eax                        ; not from V86 mode: acknowledged and dropped
        mov al, 20h
        out 20h, al
        pop eax
        add esp, 4
        iretd

; --- the V86 monitor ---------------------------------------------------------------------------------
; Its frame, EBP at the saved EBP: [ebp+4] the error code or vector, +8 EIP, +12 CS, +16 EFLAGS,
; +20 ESP, +24 SS, then ES, DS, FS, GS; PUSHAD's EAX at [ebp-4]. ES is flat.
v86irq: push ebp
        mov ebp, esp
        pushad
        mov ax, SEL_D32
        mov ds, ax
        mov ax, SEL_FLAT
        mov es, ax
        inc dword [n_irq]
        movzx ebx, byte [ebp + 4]
        movzx edx, word [ebp + 8]       ; back to the instruction it came before
        call reflect
        jmp v86_out

v86gp:  push ebp
        mov ebp, esp
        pushad
        mov ax, SEL_D32
        mov ds, ax
        mov ax, SEL_FLAT
        mov es, ax
        mov eax, [ebp + 4]
        test al, 2                      ; the IDT's: INT n at IOPL 3 through a DPL 0 gate
        jz .op
        shr eax, 3
        mov ebx, eax
        inc dword [n_gate]
        movzx edx, word [ebp + 8]
        add edx, 2
        call reflect
        jmp v86_out
.op:    movzx esi, word [ebp + 12]
        shl esi, 4
        movzx eax, word [ebp + 8]
        add esi, eax
        mov al, [es:esi]
        cmp al, 0FAh
        je .cli
        cmp al, 0FBh
        je .sti
        cmp al, 9Ch
        je .pushf
        cmp al, 9Dh
        je .popf
        cmp al, 0CFh
        je .iret
        cmp al, 0CDh
        je .int
        cmp al, 0E4h
        je .in
        cmp al, 0EEh
        je .outdx
        mov word [cur], s_badgp
        jmp teardown
.cli:   mov byte [vif], 0
        inc dword [n_cli]
        jmp .one
.sti:   mov byte [vif], 1
        inc dword [n_sti]
        jmp .one
.pushf: inc dword [n_pushf]
        call vflags
        call vpush
        jmp .one
.popf:  inc dword [n_popf]
        call vpop
        call setflags
        jmp .one
.iret:  inc dword [n_iret]
        call vpop
        mov [ebp + 8], eax
        call vpop
        mov [ebp + 12], eax
        call vpop
        call setflags
        jmp v86_out
.int:   movzx ebx, byte [es:esi + 1]
        cmp bl, 0FDh                    ; the way out, met at IOPL 0: a step failed
        je teardown
        cmp bl, 0FEh                    ; IOPL 3 from here
        jne .reflect
        or dword [ebp + 16], 3000h
        add word [ebp + 8], 2
        jmp v86_out
.reflect:
        inc dword [n_int]
        movzx edx, word [ebp + 8]
        add edx, 2
        call reflect
        jmp v86_out
.in:    cmp byte [es:esi + 1], 0E0h
        jne .bad
        inc dword [n_in]
        mov byte [ebp - 4], 5Ah         ; AL
        add word [ebp + 8], 2
        jmp v86_out
.outdx: cmp word [ebp - 12], 3C5h       ; OUT DX, AL to the sequencer: counted, then made
        jne .bad
        inc dword [n_vga]
        mov dx, 3C5h
        mov al, [ebp - 4]
        out dx, al
        jmp .one
.bad:   mov word [cur], s_badgp
        jmp teardown
.one:   inc word [ebp + 8]
v86_out:
        popad
        pop ebp
        add esp, 4
        iretd

; EBX the vector, EDX the return IP: INT n as real mode takes it, onto V86 mode's stack.
reflect:
        call vflags
        call vpush
        mov ax, [ebp + 12]
        call vpush
        mov ax, dx
        call vpush
        mov byte [vif], 0
        and dword [ebp + 16], ~100h     ; TF
        movzx eax, word [es:ebx * 4]
        mov [ebp + 8], eax
        movzx eax, word [es:ebx * 4 + 2]
        mov [ebp + 12], eax
        ret

; AX: FLAGS as V86 code sees them, IF the virtual one.
vflags: mov eax, [ebp + 16]
        and eax, 0FDFFh
        cmp byte [vif], 0
        je .done
        or eax, 200h
.done:  ret

; FLAGS from AX: its arithmetic flags, TF, DF and OF; its IF the virtual one, the real one kept set.
setflags:
        test eax, 200h
        setnz byte [vif]
        and eax, 0DD5h
        and dword [ebp + 16], ~0DD5h
        or [ebp + 16], eax
        ret

vpush:  sub word [ebp + 20], 2
        movzx edi, word [ebp + 24]
        shl edi, 4
        movzx ecx, word [ebp + 20]
        add edi, ecx
        mov [es:edi], ax
        ret

vpop:   movzx edi, word [ebp + 24]
        shl edi, 4
        movzx ecx, word [ebp + 20]
        add edi, ecx
        movzx eax, word [es:edi]
        add word [ebp + 20], 2
        ret

; INT FDh from V86 mode at IOPL 3, through a DPL 3 gate: out of V86 mode. Frame: EIP, CS, EFLAGS, ESP,
; SS, ES, DS, FS, GS.
v86done:
        mov bx, ds
        mov cx, es
        or bx, cx
        mov cx, fs
        or bx, cx
        mov cx, gs
        or bx, cx
        mov ax, SEL_D32
        mov ds, ax
        cmp word [cur], s_v86done
        jne teardown
        mov word [cur], s_v86out
        test bx, bx
        jnz teardown
        test dword [esp + 8], 20000h
        jz teardown
        movzx eax, word [rm_seg]
        cmp [esp + 4], eax
        jne teardown
        cmp [esp + 24], eax
        jne teardown
        mov word [cur], s_counts        ; every CLI and STI at IOPL 0 trapped, none at IOPL 3
        mov eax, [loops]
        inc eax
        cmp [n_cli], eax
        jne teardown
        cmp [n_sti], eax
        jne teardown
        cmp dword [n_pushf], 2
        jne teardown
        cmp dword [n_popf], 1
        jne teardown
        cmp dword [n_in], 1
        jne teardown
        cmp dword [n_irq], 3
        jb teardown
        cmp dword [n_int], 1
        jb teardown
        cmp dword [n_iret], 1
        jb teardown
        cmp dword [n_gate], 1
        jb teardown
        mov word [cur], s_ok
teardown:
        cli
        mov ax, SEL_D32
        mov ds, ax
        jmp SEL_C16:pm16

; --- V86 mode ----------------------------------------------------------------------------------------
        bits 16
v86a:   mov word [cur], s_hello
        mov dx, s_hello1
        mov ah, 9
        int 21h                         ; #GP at IOPL 0, reflected into DOS
        cmp byte [80h], 0               ; any command tail: end here, inside the monitor, for DOS to
        je .on                          ; put the CPU back in real mode
        mov ax, 4C00h
        int 21h
.on:    mov word [cur], s_vif           ; the virtual IF through CLI, STI, PUSHF and POPF
        cli
        pushf
        pop ax
        test ax, 200h
        jnz v86_out_step
        sti
        pushf
        pop ax
        test ax, 200h
        jz v86_out_step
        push ax
        popf
        mov word [cur], s_v86io         ; port E0h answered by the monitor; 61h straight through
        in al, 0E0h
        cmp al, 5Ah
        jne v86_out_step
        in al, 61h
        mov word [cur], s_v86vga        ; INT 10h's mode set makes its register writes with the guest's
        mov ah, 3                       ; own OUTs: the sequencer's six trapped by the bitmap (mode 3,
        xor bh, bh                      ; the screen and the cursor kept)
        int 10h
        push dx
        mov ax, 83h
        int 10h
        pop dx
        mov ah, 2
        xor bh, bh
        int 10h
        cmp dword [n_vga], 6
        jne v86_out_step
        mov word [cur], s_v86irq        ; IRQ 0 reflected into the BIOS until three ticks pass
        mov ax, 40h
        mov es, ax
        mov bx, [es:6Ch]
.wait:  cli
        sti
        inc dword [loops]
        mov ax, [es:6Ch]
        sub ax, bx
        cmp ax, 3
        jb .wait
        mov word [cur], s_iopl3
        int 0FEh                        ; the monitor: IOPL 3 from here
        mov dx, s_hello2
        mov ah, 9
        int 21h                         ; through its DPL 0 gate: #GP(10Ah), reflected
        cli                             ; not trapped now
        sti
        mov word [cur], s_v86done
v86_out_step:
        int 0FDh                        ; out of V86 mode (at IOPL 0, through the monitor's #GP)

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

gates:  dw 08h, irq08h, 8E00h           ; vector, handler, access: P, DPL, a 386 interrupt gate
        dw 09h, irq09h, 8E00h
        dw 0Ah, irq0Ah, 8E00h
        dw 0Bh, irq0Bh, 8E00h
        dw 0Ch, irq0Ch, 8E00h
        dw 0Dh, gp, 8E00h
        dw 0Eh, irq0Eh, 8E00h
        dw 0Fh, irq0Fh, 8E00h
        dw 0FBh, never, 8E00h           ; DPL 0: ring 3's INT is #GP
        dw 0FCh, back3, 0EE00h          ; DPL 3
        dw 0FDh, v86done, 0EE00h        ; DPL 3
        dw 0FFFFh

        align 8
gdt:    dq 0
        dw 0FFFFh, 0, 9A00h, 0040h      ; 08h: 32-bit code here, ring 0
        dw 0FFFFh, 0, 9200h, 0040h      ; 10h: 32-bit data here, ring 0 (its stack)
        dw 0FFFFh, 0, 9A00h, 0000h      ; 18h: 16-bit code here
        dw 0FFFFh, 0, 9200h, 0000h      ; 20h: 16-bit data here, 64 KiB, for real mode after
        dw 0FFFFh, 0, 9200h, 008Fh      ; 28h: flat data, 4 GiB
        dw tss_end - tss - 1, 0, 8900h, 0   ; 30h: a free 386 TSS
        dw 0FFFFh, 0, 0FA00h, 0040h     ; 38h: 32-bit code here, ring 3
        dw 0FFFFh, 0, 0F200h, 0040h     ; 40h: 32-bit data here, ring 3 (its stack)
        dw gate0, SEL_C32, 0EC02h, 0    ; 48h: a 386 call gate, DPL 3, two parameters
gdt_end:
        align 8
idt:    times 256 dq 0
idt_end:
tss:    times 104 db 0
iomap:  times 128 db 0                  ; ports 000h-3FFh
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
skip    db 0
vif     db 0
gp_err  dd 0
gp_cs   dd 0
gp_ss   dd 0
gp_esp  dd 0
gp_hits dd 0
never_hits dd 0
gate_ok dd 0
loops   dd 0
n_cli   dd 0
n_sti   dd 0
n_pushf dd 0
n_popf  dd 0
n_iret  dd 0
n_int   dd 0
n_in    dd 0
n_vga   dd 0
n_irq   dd 0
n_gate  dd 0
cur     dw 0
s_ok      db "V86MON OK", 13, 10, "$"
s_pm      db "V86MON: into protected mode", 13, 10, "$"
s_ring3   db "V86MON: into ring 3", 13, 10, "$"
s_dpl     db "V86MON: a ring-0 selector at ring 3", 13, 10, "$"
s_cli     db "V86MON: CLI above IOPL", 13, 10, "$"
s_ports   db "V86MON: the I/O bitmap at ring 3", 13, 10, "$"
s_intdpl  db "V86MON: INT through a DPL 0 gate", 13, 10, "$"
s_gate    db "V86MON: the call gate", 13, 10, "$"
s_back    db "V86MON: back to ring 0", 13, 10, "$"
s_v86     db "V86MON: into V86 mode", 13, 10, "$"
s_hello   db "V86MON: INT 21h from V86 mode", 13, 10, "$"
s_vif     db "V86MON: CLI, STI, PUSHF, POPF trapped", 13, 10, "$"
s_v86io   db "V86MON: V86 mode's port I/O", 13, 10, "$"
s_v86vga  db "V86MON: INT 10h's mode set through the I/O bitmap", 13, 10, "$"
s_v86irq  db "V86MON: IRQ 0 reflected", 13, 10, "$"
s_iopl3   db "V86MON: IOPL 3", 13, 10, "$"
s_v86done db "V86MON: out of V86 mode", 13, 10, "$"
s_v86out  db "V86MON: V86 mode's frame on ring 0's stack", 13, 10, "$"
s_counts  db "V86MON: the monitor's counts", 13, 10, "$"
s_badgp   db "V86MON: a #GP the monitor does not know", 13, 10, "$"
s_hello1  db "V86MON: hello from V86 mode", 13, 10, "$"
s_hello2  db "V86MON: hello again, at IOPL 3", 13, 10, "$"
