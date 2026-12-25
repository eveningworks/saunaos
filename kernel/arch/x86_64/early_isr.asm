; The CPU exceptions' entries until idt_init(): kernel/core/early_fault.c.
; The frame is isr.asm's, so the panic report reads either. No swapgs and
; no IST: ring 3 and the TSS do not exist yet.
bits 64

extern early_fault

section .text

%define EARLY_STUB 16   ; idt.c steps by it

global early_isr_stubs
align 16
early_isr_stubs:
%assign i 0
%rep 32
    align EARLY_STUB
%if !(i == 8 || (i >= 10 && i <= 14) || i == 17 || i == 21 || i == 29 || i == 30)
    push qword 0        ; the CPU pushes an error code for the others
%endif
    push qword i
    jmp near early_common
%assign i i+1
%endrep

align 16
early_common:
    cld
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp
    mov rbx, rsp
    and rsp, -16
    call early_fault    ; returns only for an NMI
    mov rsp, rbx
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq
