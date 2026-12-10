; nestdpmi.com -- a DPMI client that starts another, as DJGPP's gcc starts cc1
; (userland/utils/w16/dosdpmi16.c), for tools/hostchecks/dos16_hostcheck.py.
;
; The parent switches to protected mode as a 16-bit client, makes a selector of its own, then runs
; ITSELF with the tail " C" through 0300h's INT 21h 4B00h. The copy switches too -- nested over the
; waiting parent -- makes a selector and ends from protected mode with that selector's index as its
; exit code. Back in the parent: the child's selector is gone (LAR fails), its own still loads and
; reads, and a second EXEC of the copy nests again. Prints "NESTDPMI OK" and ends with 0, or names
; the step that failed and ends with 1. The copy ends with FFh when its switch is refused.
;
; The parent's real-mode callback (0303h) is INT 60h's vector, and the copy reaches it through 0300h:
; it runs AS THE PARENT -- 0204h finds the parent's own INT 61h handler -- and the copy goes on after
; it (FDh when its 0300h failed). The first copy (tail " W") waits a second of BIOS ticks first,
; nested, for the snapshot section to save it there.
        bits 16
        org 0x100

%macro step 1                           ; the step about to run, named if it fails
        mov word [cur], %1
%endmacro

start:
        mov [rmseg], cs
        mov ah, 4Ah                     ; 64 KiB, the rest for the copy and the hosts' data
        mov bx, 1000h
        int 21h
        cmp byte [80h], 2               ; " C": the copy
        jne parent
        cmp byte [82h], 'C'
        je child
        cmp byte [82h], 'W'
        je child

parent:
        step s_switch
        call get_entry
        jc rm_bad
        xor ax, ax                      ; a 16-bit client
        call far [entry]
        jc rm_bad

        step s_own                      ; a selector of the parent's, onto the BIOS data area
        call make_sel
        jc bad
        mov [mysel], ax

        step s_cb                       ; INT 60h in real mode: a callback, whose procedure checks it
        mov [pdsel], ds                 ; runs as this client (its INT 61h) and counts
        mov [pcs], cs
        mov ax, 0205h
        mov bl, 61h
        mov cx, cs
        mov dx, pm61
        int 31h
        jc bad
        push es
        push ds
        pop es
        mov si, cb_proc
        mov di, cbregs
        push ds
        push cs
        pop ds
        mov ax, 0303h
        int 31h
        pop ds
        pop es
        jc bad
        mov ax, 0201h
        mov bl, 60h
        int 31h
        jc bad

        step s_exec
        call run_copy
        jc bad
        cmp al, 0FFh                    ; the copy's switch was refused
        je bad
        mov [childidx], al

        step s_cbran                    ; the copy's INT 60h ran the parent's procedure, as the parent
        cmp word [cbwrong], 0
        jne bad
        cmp word [cbcount], 1
        jne bad

        step s_gone                     ; the copy's selector went with it
        movzx ax, byte [childidx]
        shl ax, 3
        or ax, 7
        lar dx, ax
        jz bad

        step s_kept                     ; the parent's own still loads and reads
        lar dx, [mysel]
        jnz bad
        mov es, [mysel]
        cmp word [es:0], 0              ; a read through it: no fault
        push ds
        pop es

        step s_again                    ; a second child nests as the first did, without the wait
        mov byte [tail + 2], 'C'
        call run_copy
        jc bad
        cmp al, 0FFh
        je bad

        mov dx, m_ok
        call say
        mov ax, 4C00h
        int 21h

bad:                                    ; protected mode: name the step, end with 1
        mov dx, m_fail
        call say
        mov dx, [cur]
        call say
        mov ax, 4C01h
        int 21h

; The copy, through real mode's INT 21h 4B00h; AL its exit code, CF if the EXEC failed.
run_copy:
        mov ax, [rmseg]
        mov [pblock + 4], ax
        mov [pblock + 8], ax
        mov [pblock + 12], ax
        call rm_clear
        mov dword [rm_eax], 4B00h
        mov dword [rm_edx], self
        mov dword [rm_ebx], pblock
        mov ax, [rmseg]
        mov [rm_ds], ax
        mov [rm_es], ax
        call rm_int21
        jc .no
        test byte [rm_flags], 1
        jnz .no
        call rm_clear                   ; 4Dh: the copy's exit code
        mov dword [rm_eax], 4D00h
        call rm_int21
        jc .no
        mov al, [rm_eax]
        clc
.no:    ret

; Prints the '$' string at DS:DX (DX an offset in this program) through real mode's 09h.
say:
        push dx
        call rm_clear
        pop dx
        mov [rm_edx], dx
        mov byte [rm_eax + 1], 9
        mov ax, [rmseg]
        mov [rm_ds], ax
        ; fall through
rm_int21:                               ; 0300h: real mode's INT 21h with rmcall's registers
        push es
        push ds
        pop es
        mov ax, 0300h
        mov bx, 21h
        xor cx, cx
        mov di, rmcall
        int 31h
        pop es
        ret

rm_clear:
        push es
        push ds
        pop es
        mov di, rmcall
        mov cx, 50
        xor al, al
        rep stosb
        pop es
        ret

; 0000h's new selector, based at 400h with a 255-byte limit: AX, CF on failure.
make_sel:
        mov ax, 0000h
        mov cx, 1
        int 31h
        jc .no
        mov bx, ax
        push ax
        mov ax, 0007h
        xor cx, cx
        mov dx, 400h
        int 31h
        pop bx
        jc .no
        push bx
        mov ax, 0008h
        xor cx, cx
        mov dx, 0FFh
        int 31h
        pop ax
.no:    ret

; --- the copy -----------------------------------------------------------------------------------
child:
        call get_entry
        jc .refused
        xor ax, ax
        call far [entry]
        jc .refused
        call make_sel                   ; protected mode, nested: a selector, its index the exit code
        jc .pm_bad
        push ax
        cmp byte [82h], 'W'             ; the first copy: a second of BIOS ticks in protected mode,
        jne .called                     ; nested, where the snapshot section saves the chain of clients
        push es
        mov ax, 40h
        mov es, ax
        mov dx, [es:6Ch]
.wait:  mov ax, [es:6Ch]
        sub ax, dx
        cmp ax, 18
        jb .wait
        pop es
.called:
        call rm_clear                   ; the parent's callback, through real mode's INT 60h
        push es
        push ds
        pop es
        mov ax, 0300h
        mov bx, 60h
        xor cx, cx
        mov di, rmcall
        int 31h
        pop es
        pop ax
        jc .cb_bad
        shr ax, 3
        mov ah, 4Ch
        int 21h
.pm_bad:
        mov ax, 4CFEh
        int 21h
.cb_bad:
        mov ax, 4CFDh
        int 21h
.refused:
        mov ax, 4CFFh
        int 21h

get_entry:                              ; 1687h's entry, and a block for the host's data
        mov ax, 1687h
        int 2Fh
        test ax, ax
        jnz .bad
        mov [entry], di
        mov [entry + 2], es
        mov bx, si
        mov ah, 48h
        int 21h
        jc .bad
        mov es, ax
        clc
        ret
.bad:   stc
        ret

; The callback's procedure: DS:SI the real-mode stack, ES:DI the structure. Counts a run as the
; parent (its own INT 61h in 0204h), else marks it wrong; returns as real mode's IRET would.
cb_proc:
        push ds
        push si
        mov ax, 0204h
        mov bl, 61h
        int 31h
        mov ds, [cs:pdsel]
        cmp cx, [pcs]
        jne .wrong
        cmp dx, pm61
        jne .wrong
        inc word [cbcount]
        jmp .ret
.wrong: inc word [cbwrong]
.ret:   pop si
        pop ds
        cld
        lodsw                           ; the IRET frame INT 60h pushed: IP, CS, FLAGS
        mov [es:di + 2Ah], ax
        lodsw
        mov [es:di + 2Ch], ax
        lodsw
        mov [es:di + 20h], ax
        add word [es:di + 2Eh], 6
        iret

pm61:   iret                            ; the parent's own INT 61h: only 0204h looks at it

rm_bad:
        mov dx, m_fail
        mov ah, 9
        int 21h
        mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

m_ok     db "NESTDPMI OK", 13, 10, "$"
m_fail   db "NESTDPMI FAILED: $"
s_switch db "the mode switch", 13, 10, "$"
s_own    db "the parent's selector", 13, 10, "$"
s_exec   db "the nested copy", 13, 10, "$"
s_cb     db "the parent's callback", 13, 10, "$"
s_cbran  db "the callback ran as the parent", 13, 10, "$"
s_gone   db "the copy's selector outlived it", 13, 10, "$"
s_kept   db "the parent's selector after the copy", 13, 10, "$"
s_again  db "a second nested copy", 13, 10, "$"
self     db "NESTDPMI.COM", 0
pblock   dw 0, tail, 0, 0x5C, 0, 0x6C, 0
tail     db 2, " W", 13
cur      dw s_switch
rmseg    dw 0
mysel    dw 0
childidx db 0
pdsel    dw 0
pcs      dw 0
cbcount  dw 0
cbwrong  dw 0
cbregs   times 50 db 0
entry    dd 0
rmcall:                                 ; 0300h's real-mode registers, 50 bytes
rm_edi   dd 0
rm_esi   dd 0
rm_ebp   dd 0
         dd 0
rm_ebx   dd 0
rm_edx   dd 0
rm_ecx   dd 0
rm_eax   dd 0
rm_flags dw 0
rm_es    dw 0
rm_ds    dw 0
rm_fs    dw 0
rm_gs    dw 0
rm_ip    dw 0
rm_cs    dw 0
rm_sp    dw 0
rm_ss    dw 0
