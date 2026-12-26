; dpmitest.com -- the DPMI host and the XMS driver (userland/utils/w16/dosdpmi16.c, xms16.c), for
; tools/hostchecks/dos16_hostcheck.py. In real mode: IOPL kept in FLAGS, as a 386's real mode keeps it
; (DOS/4GW refuses a 286), and the user vectors 60h-67h null (it looks for free ones); XMS's version, a block allocated, a copy there
; and back, locked for its address, freed. Then INT 2Fh 1687h and the switch as a 32-bit client, and
; in protected mode: the version; SGDT and SIDT, which ring 3 may run; a descriptor made over this program's memory and read through; a
; real-mode segment's selector; INT 21h reflected down (02h, DL a character); 0300h's INT 21h 09h
; printing from real-mode memory; a protected-mode IRQ 0 handler counting while the program waits
; in protected mode, chaining down to the BIOS; an INT 1Ch handler, which the BIOS's timer reaches
; from real mode and which chains back down; IRQ 0 again WHILE A 0301h CALL RUNS IN REAL MODE (the
; interrupt comes up to the handler); a
; real-mode callback called from real mode; a divide error caught by 0203h's handler and stepped
; over; an expand-down segment read above its limit, its E bit read back by 000Bh and LAR, and a read
; below it a #GP stepped over; a store through a code selector (DOSBox's rule); DOS memory; a freed selector popped as null; selector 40h over the BIOS data area; linear
; memory; the virtual interrupt flag; a raw switch down and back; an IRQ 1 handler reading port 60h
; and chaining down to the BIOS's, two grey Downs leaving two keys; a tick reflected down to real
; mode resuming the code it stopped with that code's own FLAGS, though the handler that chained to
; the host's set CF. Prints "DPMI OK" and ends with 0,
; or names the step that failed and ends with 1.
        bits 16
        org 0x100

RS_EDX equ 0x14
RS_EAX equ 0x1C
RS_DS  equ 0x24
RS_IP  equ 0x2A
RS_CS  equ 0x2C
RS_SP  equ 0x2E

%macro rmsay 1                          ; real mode: print a $-string
        mov dx, %1
        mov ah, 9
        int 21h
%endmacro
%macro pmsay 1                          ; protected mode: print a $-string through 0300h's INT 21h
        mov word [rs + RS_EDX], %1
        call pm_print
%endmacro
%macro step 1                           ; the step about to run, named if it fails
        mov word [cur], %1
%endmacro

start:
        mov [rmseg], cs
        mov ah, 4Ah                     ; 64 KiB for us, the rest for the host's data
        mov bx, 1000h
        int 21h

; --- the machine DOS extenders look at first -----------------------------------------------------
        step s_386                      ; a 386's real mode keeps IOPL: a 286's holds it clear
        pushf
        pop ax
        or ax, 3000h
        push ax
        popf
        pushf
        pop ax
        test ax, 3000h
        jz rm_bad
        and ax, 0CFFFh
        push ax
        popf
        step s_free                     ; the user vectors are free: 0000:0000, as DOS leaves them (67h is EMS's)
        push ds
        xor ax, ax
        mov ds, ax
        mov ax, [60h * 4]
        or ax, [66h * 4 + 2]
        pop ds
        jnz rm_bad

; --- XMS, in real mode -----------------------------------------------------------------------
        step s_xms
        mov ax, 4300h
        int 2Fh
        cmp al, 80h
        jne rm_bad
        mov ax, 4310h
        int 2Fh
        mov [xms], bx
        mov [xms + 2], es
        mov ah, 0
        call far [xms]
        cmp ax, 0300h
        jne rm_bad
        mov ah, 9                       ; 64 KiB
        mov dx, 64
        call far [xms]
        cmp ax, 1
        jne rm_bad
        mov [xh], dx
        ; the move: length, source handle and offset, destination handle and offset
        mov word [xmove + 0], 16
        mov word [xmove + 2], 0
        mov word [xmove + 4], 0         ; src handle 0
        mov word [xmove + 6], xsrc      ; src seg:off
        mov [xmove + 8], cs
        mov ax, [xh]
        mov [xmove + 10], ax            ; dst handle
        mov word [xmove + 12], 0x100    ; dst offset
        mov word [xmove + 14], 0
        mov si, xmove
        mov ah, 0Bh
        call far [xms]
        cmp ax, 1
        jne rm_bad
        mov ax, [xh]                    ; and back, into xdst
        mov [xmove + 4], ax
        mov word [xmove + 6], 0x100
        mov word [xmove + 8], 0
        mov word [xmove + 10], 0
        mov word [xmove + 12], xdst
        mov [xmove + 14], cs
        mov si, xmove
        mov ah, 0Bh
        call far [xms]
        cmp ax, 1
        jne rm_bad
        mov si, xsrc
        mov di, xdst
        push ds
        pop es
        mov cx, 16
        repe cmpsb
        jne rm_bad
        mov ah, 0Ch                     ; locked: an address past the first megabyte
        mov dx, [xh]
        call far [xms]
        cmp ax, 1
        jne rm_bad
        cmp dx, 11h
        jb rm_bad
        mov ah, 0Ah                     ; a locked block is not freed
        mov dx, [xh]
        call far [xms]
        cmp ax, 0
        jne rm_bad
        mov ah, 0Dh
        mov dx, [xh]
        call far [xms]
        mov ah, 0Ah
        mov dx, [xh]
        call far [xms]
        cmp ax, 1
        jne rm_bad

; --- the switch ----------------------------------------------------------------------------
        step s_switch
        mov ax, 1687h
        int 2Fh
        test ax, ax
        jnz rm_bad
        test bx, 1
        jz rm_bad
        mov [entry], di
        mov [entry + 2], es
        mov bx, si                      ; the host's data
        mov ah, 48h
        int 21h
        jc rm_bad
        mov es, ax
        mov ax, 1                       ; a 32-bit client
        call far [entry]
        jc rm_bad

; --- protected mode --------------------------------------------------------------------------
        mov [dsel], ds
        mov [csel], cs
        mov ax, ds
        mov es, ax
        mov word [rs + RS_EAX], 0900h   ; 0300h prints with AH 09h from this program's real-mode segment
        mov ax, [rmseg]
        mov [rs + RS_DS], ax
        pmsay m_pm

        step s_version
        mov ax, 0400h
        int 31h
        jc bad
        cmp ax, 005Ah
        jne bad
        test bx, 1
        jz bad

        step s_sgdt                     ; ring 3 may look at the tables: six bytes stored, no fault
        mov byte [tabs + 5], 0EEh       ; ...the base's top byte, which no table of ours has
        mov byte [tabs + 11], 0EEh
        sgdt [tabs]
        sidt [tabs + 6]
        cmp byte [tabs + 5], 0EEh
        je bad
        cmp byte [tabs + 11], 0EEh
        je bad
        step s_desc                     ; a descriptor over this segment: its bytes are ours
        xor ax, ax
        mov cx, 1
        int 31h
        jc bad
        mov [nsel], ax
        mov bx, ax
        movzx edx, word [rmseg]
        shl edx, 4
        mov cx, dx
        shr edx, 16
        xchg cx, dx                     ; CX:DX the base
        mov ax, 7
        int 31h
        jc bad
        mov bx, [nsel]
        xor cx, cx
        mov dx, 0FFFFh
        mov ax, 8
        int 31h
        jc bad
        mov fs, [nsel]
        mov ax, [fs:probe]
        cmp ax, [probe]
        jne bad

        step s_seg                      ; the BDA's selector: its timer count moves
        mov ax, 2
        mov bx, 40h
        int 31h
        jc bad
        mov gs, ax

        step s_reflect                  ; INT 21h 02h from protected mode, reflected
        mov dl, '['
        mov ah, 2
        int 21h
        mov dl, ']'
        mov ah, 2
        int 21h
        pmsay m_crlf
        mov ax, 3000h                   ; and its results come back up
        int 21h
        cmp al, 6
        jne bad

        step s_irq_pm                   ; IRQ 0 in protected mode
        mov ax, 0204h
        mov bl, 8
        int 31h
        mov [old8], edx
        mov [old8 + 4], cx
        mov ax, 0205h
        mov bl, 8
        mov cx, cs
        mov edx, irq0
        int 31h
        jc bad
        mov eax, [gs:6Ch]
        mov [tick0], eax
        sti
.wait:  cmp word [ticks], 3
        jb .wait
        mov eax, [gs:6Ch]               ; chained down: the BIOS counted them too
        cmp eax, [tick0]
        je bad

        step s_route                    ; INT 1Ch, which real mode's timer calls: routed up to ours
        mov ax, 0204h
        mov bl, 1Ch
        int 31h
        mov [old1c], edx
        mov [old1c + 4], cx
        mov ax, 0205h
        mov bl, 1Ch
        mov cx, cs
        mov edx, int1c
        int 31h
        jc bad
.wait1c: cmp word [ticks1c], 2
        jb .wait1c
        mov ax, 0205h                   ; the host's own again: real mode's vector back
        mov bl, 1Ch
        mov cx, [old1c + 4]
        mov edx, [old1c]
        int 31h

        step s_irq_rm                   ; IRQ 0 while real mode runs: up to the handler
        mov byte [flag], 0
        mov word [ticks], 0
        mov word [rs2 + RS_IP], rmwait
        mov ax, [rmseg]
        mov [rs2 + RS_CS], ax
        mov word [rs2 + 0x20], 0202h    ; IF on in real mode
        mov ax, 0301h
        xor bx, bx
        xor cx, cx
        mov edi, rs2
        int 31h
        jc bad
        cmp byte [flag], 1
        jne bad
        cmp word [ticks], 3
        jb bad

        step s_callback                 ; a real-mode callback, called from real mode
        push ds
        mov ax, ds
        mov es, ax
        mov ax, cs
        mov ds, ax
        mov esi, cbproc
        mov edi, rs3
        mov ax, 0303h
        int 31h
        pop ds
        jc bad
        mov [cbaddr], dx
        mov [cbaddr + 2], cx
        mov word [rs2 + RS_IP], rmcall
        mov ax, [rmseg]
        mov [rs2 + RS_CS], ax
        mov word [rs2 + 0x20], 0202h
        mov word [rs2 + RS_SP], 0
        mov word [rs2 + 0x30], 0
        mov ax, 0301h
        xor bx, bx
        xor cx, cx
        mov edi, rs2
        int 31h
        jc bad
        cmp byte [cbmark], 1
        jne bad
        cmp word [rs2 + RS_EAX], 1234h  ; what the callback's registers came back as
        jne bad

        step s_exc                      ; a divide error, caught and stepped over
        mov ax, 0203h
        mov bl, 0
        mov cx, cs
        mov edx, exc0
        int 31h
        jc bad
        xor cx, cx
        mov ax, 1
        xor dx, dx
        div cx                          ; 2 bytes: F7 F1
        cmp byte [excmark], 1
        jne bad

        step s_down                     ; an expand-down segment: offsets ABOVE its limit (Comanche's stack)
        xor ax, ax
        mov cx, 1
        int 31h
        jc bad
        mov [nsel], ax
        mov bx, ax
        movzx edx, word [rmseg]
        shl edx, 4
        mov cx, dx
        shr edx, 16
        xchg cx, dx                     ; CX:DX this program's base
        mov ax, 7
        int 31h
        jc bad
        mov ax, 9                       ; P, DPL 3, data, expand-down, writable; 16-bit
        mov bx, [nsel]
        mov cx, 00F6h
        int 31h
        jc bad
        mov ax, 8                       ; valid: 100h-FFFFh
        mov bx, [nsel]
        xor cx, cx
        mov dx, 0FFh
        int 31h
        jc bad
        mov fs, [nsel]
        mov ax, [fs:probe]              ; above the limit: this program's bytes
        cmp ax, [probe]
        jne bad
        mov ax, 000Bh                   ; the E bit read back...
        mov bx, [nsel]
        push ds
        pop es
        mov edi, dbuf
        int 31h
        jc bad
        cmp byte [dbuf + 5], 0F6h
        jne bad
        lar ax, [nsel]                  ; ...and by LAR
        cmp ah, 0F6h
        jne bad
        mov ax, 0202h                   ; below the limit: a #GP, stepped over by a handler of its
        mov bl, 0Dh                     ; own, the host's put back after it -- so a later step's #GP
        int 31h                         ; still ends the program
        jc bad
        mov [old13], edx
        mov [old13 + 4], cx
        mov ax, 0203h
        mov bl, 0Dh
        mov cx, cs
        mov edx, exc13
        int 31h
        jc bad
        mov byte [excmark], 0
        mov al, [fs:10h]                ; 4 bytes: 64 A0 10 00
        mov ax, 0203h
        mov bl, 0Dh
        mov edx, [old13]
        mov cx, [old13 + 4]
        int 31h
        jc bad
        cmp byte [excmark], 1
        jne bad

        step s_cwrite                   ; a store through a readable CODE selector goes through for a
        xor ax, ax                      ; DOS client, as DOSBox lets it (Descent 1.5's HMIMDRV.386:
        mov cx, 1                       ; push cs / pop es / mov es:[...])
        int 31h
        jc bad
        mov [nsel], ax
        mov bx, ax
        movzx edx, word [rmseg]
        shl edx, 4
        mov cx, dx
        shr edx, 16
        xchg cx, dx                     ; CX:DX this program's base
        mov ax, 7
        int 31h
        jc bad
        mov ax, 8
        mov bx, [nsel]
        xor cx, cx
        mov dx, 0FFFFh
        int 31h
        jc bad
        mov ax, 9                       ; P, DPL 3, code, readable; 16-bit
        mov bx, [nsel]
        mov cx, 00FAh
        int 31h
        jc bad
        mov es, [nsel]
        mov byte [es:cwbyte], 5Ah
        cmp byte [cwbyte], 5Ah          ; seen through the data selector
        jne bad
        mov ax, 000Bh                   ; and the host's own store into a buffer there (ES:EDI)
        mov bx, [nsel]
        mov edi, dbuf
        int 31h
        jc bad
        cmp byte [dbuf + 5], 0FAh
        jne bad
        push ds
        pop es
        mov ax, 0001h
        mov bx, [nsel]
        int 31h
        jc bad

        step s_dosmem
        mov ax, 0100h
        mov bx, 10h
        int 31h
        jc bad
        mov fs, dx
        mov byte [fs:0], 5Ah
        mov ax, 0101h
        int 31h
        jc bad

        step s_freed                    ; a selector freed while a copy of it is pushed: the pop loads
        mov ax, 0100h                   ; null, as DOS/4GW 1.97's INT 31h wrapper pops one (Heretic)
        mov bx, 10h
        int 31h
        jc bad
        mov es, dx
        push es
        mov ax, 0101h
        int 31h
        jc bad
        pop es
        mov ax, es
        test ax, ax
        jnz bad
        push ds
        pop es

        step s_bda                      ; GDT selector 40h: the BIOS data area, as DOS/4GW 1.97 loads it
        mov ax, 40h
        mov fs, ax
        mov byte [fs:0F0h], 0A5h        ; the intra-application area, read back through 0002h's selector
        mov ax, 0002h
        mov bx, 40h
        int 31h
        jc bad
        mov fs, ax
        cmp byte [fs:0F0h], 0A5h
        jne bad

        step s_linear
        mov ax, 0501h
        xor bx, bx
        mov cx, 4000h
        int 31h
        jc bad
        mov [lin], cx
        mov [lin + 2], bx
        mov [handle], di
        mov [handle + 2], si
        xor ax, ax
        mov cx, 1
        int 31h
        jc bad
        mov [nsel2], ax
        mov bx, ax
        mov cx, [lin + 2]
        mov dx, [lin]
        mov ax, 7
        int 31h
        mov bx, [nsel2]
        xor cx, cx
        mov dx, 3FFFh
        mov ax, 8
        int 31h
        mov fs, [nsel2]
        mov dword [fs:3FFCh], 0DEADBEEFh
        cmp dword [fs:3FFCh], 0DEADBEEFh
        jne bad
        mov ax, 0502h
        mov di, [handle]
        mov si, [handle + 2]
        int 31h
        jc bad

        step s_vif
        cli
        mov ax, 0902h
        int 31h
        cmp al, 0
        jne bad
        mov ax, 0901h
        int 31h
        mov ax, 0902h
        int 31h
        cmp al, 1
        jne bad

        step s_chain9                   ; IRQ 1 in protected mode chained down to the BIOS's INT 9, as
        mov ax, 0204h                   ; Tyrian's: both read port 60h in one interrupt and must see the
        mov bl, 9                       ; same byte, so two grey Downs (E0 50, E0 D0 each, typed by the
        int 31h                         ; host check) leave exactly two keys in the BIOS's buffer
        mov [old9], edx
        mov [old9 + 4], cx
        mov ax, 0205h
        mov bl, 9
        mov cx, cs
        mov edx, irq1
        int 31h
        jc bad
        sti
        mov eax, [gs:6Ch]               ; three seconds' ticks at most: keys that came before the hook
        add eax, 55                     ; went to the BIOS alone, and this step fails by its name
.wait9: cmp word [seen9], 8
        jae .got9
        cmp [gs:6Ch], eax
        jb .wait9
        jmp bad
.got9:
        mov eax, [gs:6Ch]               ; a couple of ticks more, for anything left in flight
        add eax, 2
.set9:  cmp [gs:6Ch], eax
        jb .set9
        mov ax, 0205h                   ; the host's own back
        mov bl, 9
        mov cx, [old9 + 4]
        mov edx, [old9]
        int 31h
        mov ax, [gs:1Ch]                ; tail - head, in the BDA's 32-byte ring
        sub ax, [gs:1Ah]
        and ax, 1Fh
        cmp ax, 4
        jne bad
        movzx ebx, word [gs:1Ah]
        cmp word [gs:ebx], 50E0h        ; both Down, its E0 kept
        jne bad
        add bx, 2
        cmp bx, 3Eh
        jb .next9
        mov bx, 1Eh
.next9: cmp word [gs:ebx], 50E0h
        jne bad
        mov ax, [gs:1Ch]                ; taken
        mov [gs:1Ah], ax

        step s_irqfl                    ; a tick reflected down to real mode resumes the code it stopped
        mov word [ticks], 0             ; with ITS flags: irq0f sets CF before chaining to the host's
        mov ax, 0205h
        mov bl, 8
        mov cx, cs
        mov edx, irq0f
        int 31h
        jc bad
        sti
.fl:    clc                             ; a tick landing anywhere in the run after it must leave CF clear
        times 16 jc bad
        cmp word [ticks], 6
        jb .fl
        mov ax, 0205h                   ; the host's own back
        mov bl, 8
        mov cx, [old8 + 4]
        mov edx, [old8]
        int 31h

        step s_raw                      ; down to real mode and back by the raw switches
        mov ax, 0306h
        int 31h
        jc bad
        mov [rm2pm], cx
        mov [rm2pm + 2], bx
        mov [pm2rm], edi
        mov [pm2rm + 4], si
        mov [savesp], esp
        mov ax, [rmseg]                 ; DS, ES, SS, SP, CS, IP for real mode
        mov cx, ax
        mov dx, ax
        mov bx, sp
        mov si, ax
        mov di, rawdown
        o32 jmp far [pm2rm]
rawback:
        mov ax, [rawmark]
        cmp ax, [rmseg]                 ; real mode wrote its CS there
        jne bad

        pmsay m_ok
        mov ax, 4C00h
        int 21h

; --- protected mode's handlers ---------------------------------------------------------------

irq0:                                   ; 32-bit frame; chains to the old handler
        push ds
        push ax
        mov ax, [cs:dsel]
        mov ds, ax
        inc word [ticks]
        cmp word [ticks], 3
        jb .on
        mov byte [flag], 1
.on:    pop ax
        pop ds
        o32 jmp far [cs:old8]

irq0f:                                  ; counts, sets CF, then the host's: none of it reaches the stopped code
        push ds
        push ax
        mov ax, [cs:dsel]
        mov ds, ax
        inc word [ticks]
        pop ax
        pop ds
        stc
        o32 jmp far [cs:old8]

irq1:                                   ; 32-bit frame: a look at port 60h, then the old handler's
        push ds
        push ax
        mov ax, [cs:dsel]
        mov ds, ax
        in al, 60h
        inc word [seen9]
        pop ax
        pop ds
        o32 jmp far [cs:old9]

int1c:                                  ; counts, and chains on (to real mode's 1Ch, not back here)
        push ds
        push ax
        mov ax, [cs:dsel]
        mov ds, ax
        inc word [ticks1c]
        pop ax
        pop ds
        o32 jmp far [cs:old1c]

cbproc:                                 ; DS:ESI the real-mode stack, ES:EDI the structure
        mov byte [es:cbmark], 1
        mov ax, [si]                    ; a RETF for the caller: its CS:IP from the stack
        mov [es:di + RS_IP], ax
        mov ax, [si + 2]
        mov [es:di + RS_CS], ax
        add word [es:di + RS_SP], 4
        mov dword [es:di + RS_EAX], 1234h
        o32 iret

exc0:                                   ; DPMI's frame: ret EIP, ret CS, error, EIP, CS, EFLAGS, ESP, SS
        push ds
        push bp
        mov bp, sp
        mov ax, [cs:dsel]
        mov ds, ax
        mov byte [excmark], 1
        add dword [ss:bp + 4 + 12], 2   ; past the DIV
        pop bp
        pop ds
        o32 retf

exc13:                                  ; the same frame: a #GP below an expand-down limit
        push ds
        push bp
        mov bp, sp
        mov ax, [cs:dsel]
        mov ds, ax
        mov byte [excmark], 1
        add dword [ss:bp + 4 + 12], 4   ; past the MOV AL, [FS:10h]
        pop bp
        pop ds
        o32 retf

pm_print:                               ; 0300h's INT 21h 09h, DX from rs
        push es
        mov ax, ds
        mov es, ax
        mov ax, 0300h
        mov bx, 21h
        xor cx, cx
        mov edi, rs
        int 31h
        pop es
        ret

bad:
        push word [cur]
        pmsay m_fail
        pop ax
        mov [rs + RS_EDX], ax
        call pm_print
        mov ax, 4C01h
        int 21h

; --- real-mode code the protected-mode side calls --------------------------------------------

rmwait:                                 ; 0301h: wait until the protected-mode IRQ 0 handler says so
        sti
.l:     cmp byte [cs:flag], 0
        je .l
        retf

rmcall:                                 ; 0301h: call the callback, as real-mode code would
        call far [cs:cbaddr]
        retf

rawdown:                                ; real mode by the raw switch: mark, then back up
        mov [rawmark], cs
        mov ax, [dsel]
        mov cx, ax
        mov dx, ax
        mov ebx, [savesp]
        mov si, [csel]
        mov edi, rawback
        jmp far [rm2pm]

rm_bad:
        rmsay m_fail
        mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; --- data ----------------------------------------------------------------------------------

m_pm     db "protected mode", 13, 10, "$"
m_crlf   db 13, 10, "$"
m_ok     db "DPMI OK", 13, 10, "$"
m_fail   db "FAILED: $"
s_386     db "386 flags", 13, 10, "$"
s_free    db "free vectors", 13, 10, "$"
s_xms     db "xms", 13, 10, "$"
s_switch  db "switch", 13, 10, "$"
s_version db "version", 13, 10, "$"
s_sgdt    db "sgdt", 13, 10, "$"
s_desc    db "descriptor", 13, 10, "$"
s_seg     db "segment", 13, 10, "$"
s_reflect db "reflect", 13, 10, "$"
s_irq_pm  db "irq in pm", 13, 10, "$"
s_route   db "route 1Ch", 13, 10, "$"
s_irq_rm  db "irq in rm", 13, 10, "$"
s_callback db "callback", 13, 10, "$"
s_exc     db "exception", 13, 10, "$"
s_down    db "expand-down segment", 13, 10, "$"
s_cwrite  db "a store through a code selector", 13, 10, "$"
s_dosmem  db "dos memory", 13, 10, "$"
s_linear  db "linear memory", 13, 10, "$"
s_bda     db "selector 40h", 13, 10, "$"
s_freed   db "freed selector popped", 13, 10, "$"
s_vif     db "vif", 13, 10, "$"
s_raw     db "raw switch", 13, 10, "$"
s_irqfl   db "irq flags", 13, 10, "$"
s_chain9  db "irq 1 chained", 13, 10, "$"
xsrc     db "0123456789ABCDEF"
xdst     times 16 db 0
probe    dw 0A55Ah
cur      dw s_386
rmseg    dw 0
dsel     dw 0
csel     dw 0
tabs     times 12 db 0
nsel     dw 0
nsel2    dw 0
xh       dw 0
flag     db 0
cbmark   db 0
excmark  db 0
cwbyte   db 0
dbuf     times 8 db 0
old13    times 6 db 0
align 4
xms      dd 0
entry    dd 0
cbaddr   dd 0
rm2pm    dd 0
tick0    dd 0
lin      dd 0
handle   dd 0
savesp   dd 0
rawmark  dw 0
ticks    dw 0
ticks1c  dw 0
old8     dd 0
         dw 0
old9     dd 0
         dw 0
seen9    dw 0
old1c    dd 0
         dw 0
pm2rm    dd 0
         dw 0
xmove    times 16 db 0
rs       times 0x32 db 0
rs2      times 0x32 db 0
rs3      times 0x32 db 0
