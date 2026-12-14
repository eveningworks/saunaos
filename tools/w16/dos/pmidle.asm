; pmidle.com -- Windows' KERNEL idle call, INT 2Fh AX 1689h, from a program's own protected mode (cpu16.c's
; gpm_int()), for tools/hostchecks/dos16_hostcheck.py under `--manager himem`: a raw switch into 32-bit
; code with its own GDT and IDT, then the call through its own 2Fh gate, whose handler IRETs, for ever --
; Program Manager's loop at rest under WIN386. The machine passes its time idle. With "8" on the command
; line AX is 1688h instead, which is no idle call: the same loop must keep the machine busy.
        bits 16
        cpu 386
        org 0x100

SEL_C32 equ 08h
SEL_D32 equ 10h

start:  mov ah, 4Ah
        mov bx, 1000h
        int 21h
        mov word [call_ax], 1689h
        mov si, 81h                     ; "8" anywhere in the command line: the control
.arg:   lodsb
        cmp al, 13
        je .go
        cmp al, '8'
        jne .arg
        mov word [call_ax], 1688h
.go:    xor eax, eax
        mov ax, cs
        shl eax, 4
        mov si, gdt + SEL_C32
        call set_base
        mov si, gdt + SEL_D32
        call set_base
        mov ebx, eax
        add eax, gdt
        mov [gdtr + 2], eax
        lea eax, [ebx + idt]
        mov [idtr + 2], eax
        mov [sp_save], sp
        cli
        lgdt [gdtr]
        lidt [idtr]
        mov eax, cr0
        or al, 1
        mov cr0, eax
        jmp dword SEL_C32:pm32

; The descriptor at SI gets the linear base in EAX.
set_base:
        mov [si + 2], ax
        push eax
        shr eax, 16
        mov [si + 4], al
        mov [si + 7], ah
        pop eax
        ret

        bits 32
pm32:   mov ax, SEL_D32
        mov ds, ax
        mov es, ax
        mov ss, ax
        movzx esp, word [sp_save]
        sti                             ; IRQ 0 on vector 8 takes the timer gate
.idle:  mov ax, [call_ax]
        int 2Fh
        jmp .idle

int2f:  iretd
tick:   push eax
        mov al, 20h
        out 20h, al
        pop eax
        iretd

        align 8
gdt:    dq 0
        dw 0FFFFh, 0                    ; 08h: 32-bit code over this segment
        db 0, 9Ah, 4Fh, 0
        dw 0FFFFh, 0                    ; 10h: 32-bit data over it
        db 0, 92h, 4Fh, 0
gdt_end:
idt:    times 8 dq 0
        dw tick, SEL_C32, 8E00h, 0      ; 08h: IRQ 0
        times 2Fh - 9 dq 0
        dw int2f, SEL_C32, 8E00h, 0     ; 2Fh: the idle call's own handler
idt_end:
gdtr:   dw gdt_end - gdt - 1
        dd 0
idtr:   dw idt_end - idt - 1
        dd 0
sp_save dw 0
call_ax dw 0
