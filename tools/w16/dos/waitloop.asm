; waitloop.com -- a translated wait loop's time passes idle (jit16.c's jit16_spin()), for
; tools/hostchecks/dos16_hostcheck.py. Its own INT 8 handler counts the BIOS's ticks into [ticks]
; and chains to the old one. Then four loops of one shape:
;   WAIT, Tomb Raider's frame limiter's: the count read, swapped with the last one, subtracted, round
;   again while nothing came -- for 36 ticks, ~2 s. Once a pass has run, the next changes nothing
;   until the interrupt does, so the JIT passes that time idle: the host check asks for most of it.
;   COUNT, the same but each pass adds one to a counter in memory -- every pass changes something,
;   so every pass must run -- until the next tick: tens of thousands of passes at
;   DOS16_CYCLES_DEFAULT's count a millisecond. One skipped would leave a handful.
;   CARRY, a register counted round the loop to 20,000 against a word in memory: its memory never
;   changes, but each pass is a different pass. Run, it takes a fraction of a tick; taken for
;   waiting, each pass would wait for one.
;   ADDR, a counter in memory to 20,000 through BX, which the pass points at the counter and then at
;   the limit: the loop head's BX names the limit alone, which never changes -- a wait to a check
;   that took its addresses from the head. Run, it is as quick as CARRY: both within 3 ticks.
; It prints "WAIT OK" and ends with 0, or "WAIT: ..." naming the loop skipped and 1.
        bits 16
        org 0x100

        mov ax, 3508h
        int 21h
        mov [old8], bx
        mov [old8 + 2], es
        mov dx, int8
        mov ax, 2508h
        int 21h

        xor cx, cx
        mov ax, [ticks]
        mov [last], ax
wait1:  mov ax, [ticks]                 ; the block the JIT finds waiting: no register carried round
        mov bx, [last]
        mov [last], ax
        sub ax, bx
        test ax, ax
        je wait1
        add cx, ax
        cmp cx, 36
        jb wait1

        mov ax, [ticks]
        mov [last], ax
count:  mov ax, [cnt]                   ; the same shape, but a pass always changes [cnt]
        add ax, 1
        mov [cnt], ax
        mov dx, [ticks]
        cmp dx, [last]
        je count

        mov si, [ticks]
        xor ax, ax
carry:  add ax, 1                       ; AX read before it is written: carried, so never a wait
        cmp ax, [limit]
        jne carry
        mov word [acnt], 0
addr:   mov bx, acnt                    ; BX written before it is read, but an address: never a wait
        mov ax, [bx]
        add ax, 1
        mov [bx], ax
        mov bx, limit
        cmp ax, [bx]
        jne addr
        mov di, [ticks]
        sub di, si

        push ds
        lds dx, [old8]
        mov ax, 2508h
        int 21h
        pop ds
        mov dx, slow
        cmp di, 3
        ja fail
        mov dx, few
        cmp word [cnt], 10000
        jb fail
        mov dx, ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h
fail:   mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

int8:   inc word [cs:ticks]
        jmp far [cs:old8]

ok:     db "WAIT OK", 13, 10, "$"
few:    db "WAIT: a pass that changed memory was skipped", 13, 10, "$"
slow:   db "WAIT: a pass that changed a register or an address was skipped", 13, 10, "$"
limit:  dw 20000
old8:   dd 0
ticks:  dw 0
last:   dw 0
cnt:    dw 0
acnt:   dw 0
