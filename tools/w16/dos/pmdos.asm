; pmdos.com -- what Borland's RTM asks of the DPMI host (userland/utils/w16/dosdpmi16.c), for
; tools/hostchecks/dos16_hostcheck.py: a 16-bit client, DOS called from protected mode with
; selectors, descriptors marked not present, and a client that stays resident.
;
; It first runs ITSELF with the tail " R": the copy switches to protected mode as a 16-bit client,
; leaves its PSP's segment in vector 61h and ends with 31h from protected mode. A second switch is
; then refused (the resident client still holds the host); freeing its PSP's block ends it, and the
; switch is made. In protected mode: 2Fh 168Ah's "MS-DOS" extension and its entry point; 51h/50h/62h
; with the PSP as a selector; 2Fh's DTA (DOS's, at PSP:80h) as a selector; a file made, found with
; DOS's DTA, found again into one set by 1Ah from here, and read into a block 48h gave as a selector,
; which 4Ah resizes and 49h frees; 25h/35h setting and reading a protected-mode vector; 34h and
; 5D06h's flags readable; 0400h's processor a 486; INT 10h's 1012h and 1017h with ES a selector; a
; file read through a selector of A000h into one plane of mode X, read back from that plane. Then
; #NP: a data selector marked not present loaded into ES, a code one reached by a far CALL and by a
; RETF -- each time the program's 0Bh handler marks it present and the instruction runs again, SP
; as it was before. Prints "PMDOS OK" and ends with 0, or names the step that failed and ends with 1.
        bits 16
        org 0x100

%macro step 1                           ; the step about to run, named if it fails
        mov word [cur], %1
%endmacro

start:
        mov [rmseg], cs
        mov ah, 4Ah                     ; 64 KiB each, the rest for the copy and the host's data
        mov bx, 1000h
        int 21h
        cmp byte [80h], 2               ; " R": the copy
        jne parent
        cmp byte [82h], 'R'
        je child

parent:
        step s_exec                     ; the copy goes resident in protected mode
        mov ax, cs
        mov [pblock + 4], ax
        mov [pblock + 8], ax
        mov [pblock + 12], ax
        mov ax, 4B00h
        mov dx, self
        mov bx, pblock
        int 21h
        push cs                         ; EXEC keeps no register but CS:IP (and SS:SP here)
        pop ds
        jc rm_bad
        mov ah, 4Dh
        int 21h
        cmp ah, 3                       ; ended resident
        jne rm_bad

        step s_held                     ; ...so the host is still its: a second client is refused
        call get_entry
        jc rm_bad
        xor ax, ax
        call far [entry]
        jnc rm_bad

        step s_freed                    ; its PSP's block freed: the client ends with it
        mov ax, 3561h
        int 21h
        mov es, bx
        mov ah, 49h
        int 21h
        jc rm_bad
        xor dx, dx                      ; vector 61h free again, as DOS left it
        push ds
        mov ds, dx
        mov ax, 2561h
        int 21h
        pop ds

        step s_switch
        mov es, [hostdata]
        xor ax, ax                      ; a 16-bit client
        call far [entry]
        jc rm_bad
        jmp pm

child:
        mov ah, 62h                     ; where the parent will find the PSP: vector 61h
        int 21h
        push ds
        mov ds, bx
        mov dx, bx
        mov ax, 2561h
        int 21h
        pop ds
        call get_entry
        jc .no
        xor ax, ax
        call far [entry]
        jc .no
        mov ax, 3100h                   ; resident, from protected mode
        mov dx, 1000h
        int 21h
.no:    mov ax, 4C01h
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
        mov [hostdata], ax
        mov es, ax
        clc
        ret
.bad:   stc
        ret

rm_bad:
        mov dx, m_fail
        mov ah, 9
        int 21h
        mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

; --- protected mode: DOS with selectors -------------------------------------------------------
pm:
        mov [dsel], ds
        mov [csel], cs
        mov [esel], es                  ; the PSP's selector, from the switch

        step s_vendor                   ; the "MS-DOS" extension, as Windows offered it
        mov ax, 168Ah
        mov si, s_msdos
        int 2Fh
        test al, al
        jnz bad
        mov [vendor], di
        mov [vendor + 2], es
        mov ax, 0100h                   ; ...whose entry refuses what it does not offer
        call far [vendor]
        jnc bad

        step s_psp                      ; the PSP as a selector, and set back by one
        mov ah, 51h
        int 21h
        cmp bx, [esel]
        jne bad
        mov ah, 50h
        int 21h
        mov ah, 62h
        int 21h
        cmp bx, [esel]
        jne bad

        step s_dta                      ; DOS's DTA, set in real mode, as a selector of PSP:80h
        mov ah, 2Fh
        int 21h
        cmp bx, 80h
        jne bad
        mov bx, es
        mov ax, 0006h
        int 31h
        jc bad
        mov ax, [rmseg]
        shl ax, 4
        cmp dx, ax
        jne bad
        mov ax, [rmseg]
        shr ax, 12
        cmp cx, ax
        jne bad

        step s_file                     ; a file from DS:DX, a selector
        mov ah, 3Ch
        xor cx, cx
        mov dx, tmpname
        int 21h
        jc bad
        mov bx, ax
        mov ah, 40h
        mov cx, 16
        mov dx, xsrc
        int 21h
        jc bad
        mov ah, 3Eh
        int 21h

        step s_find                     ; found into DOS's DTA, from protected mode
        mov ah, 4Eh
        xor cx, cx
        mov dx, tmpname
        int 21h
        jc bad
        mov ah, 2Fh
        int 21h
        lea di, [bx + 1Eh]
        mov si, tmpname
        mov cx, 10
        repe cmpsb
        jne bad

        step s_dta2                     ; ...and into one set from here
        mov ah, 1Ah
        mov dx, dta2
        int 21h
        mov ah, 4Eh
        xor cx, cx
        mov dx, tmpname
        int 21h
        jc bad
        push ds
        pop es
        mov di, dta2 + 1Eh
        mov si, tmpname
        mov cx, 10
        repe cmpsb
        jne bad
        mov ah, 2Fh
        int 21h
        mov ax, es
        cmp ax, [dsel]
        jne bad
        cmp bx, dta2
        jne bad

        step s_mem                      ; 48h's block is a selector; read into it, resized, freed
        mov ah, 48h
        mov bx, 100h
        int 21h
        jc bad
        mov [blk], ax
        mov ax, 3D00h
        mov dx, tmpname
        int 21h
        jc bad
        mov bx, ax
        mov cx, 16
        xor dx, dx
        push ds
        mov ds, [blk]
        mov ah, 3Fh
        int 21h
        pop ds
        jc bad
        cmp ax, 16
        jne bad
        mov ah, 3Eh
        int 21h
        mov es, [blk]
        xor di, di
        mov si, xsrc
        mov cx, 16
        repe cmpsb
        jne bad
        mov ah, 4Ah
        mov bx, 80h
        int 21h
        jc bad
        mov ah, 49h
        int 21h
        jc bad
        mov ah, 41h
        mov dx, tmpname
        int 21h
        jc bad

        step s_vec                      ; 25h/35h: protected mode's vector
        mov ax, 3566h
        int 21h
        mov [old66], bx
        mov [old66 + 2], es
        push ds
        mov ax, cs
        mov ds, ax
        mov dx, int66
        mov ax, 2566h
        int 21h
        pop ds
        int 66h
        cmp byte [hit66], 1
        jne bad
        mov ax, 3566h
        int 21h
        cmp bx, int66
        jne bad
        mov ax, es
        cmp ax, [csel]
        jne bad
        push ds
        mov dx, [old66]
        mov ds, [old66 + 2]
        mov ax, 2566h
        int 21h
        pop ds

        step s_flags                    ; 34h's InDOS and 5D06h's area, each a selector
        mov ah, 34h
        int 21h
        cmp byte [es:bx], 0
        jne bad
        push ds
        mov ax, 5D06h
        int 21h
        mov al, [si + 1]                ; InDOS, after the critical-error flag
        pop ds
        jc bad
        test al, al
        jnz bad
        cmp cx, dx
        jb bad

        step s_cpu                      ; 0400h's processor: a 486, the machine's default
        mov ax, 0400h
        int 31h
        cmp cl, 4
        jne bad

        step s_pal                      ; INT 10h's palette from here: ES:DX a selector (Jazz Jackrabbit)
        push ds
        pop es
        mov ax, 1012h                   ; DAC register 1 from palset
        mov bx, 1
        mov cx, 1
        mov dx, palset
        int 10h
        mov ax, 1017h                   ; ...and read back into palget
        mov bx, 1
        mov cx, 1
        mov dx, palget
        int 10h
        mov si, palset
        mov di, palget
        mov cx, 3
        repe cmpsb
        jne bad

        step s_vgard                    ; a file read into a plane of mode X through a selector of A000h
        mov ax, 0013h
        int 10h
        mov dx, 3C4h
        mov ax, 0604h                   ; chain 4 off: planar
        out dx, ax
        mov ax, 0402h                   ; map mask: plane 2 alone
        out dx, ax
        mov ax, 0002h
        mov bx, 0A000h
        int 31h
        jc bad
        mov [vsel], ax
        mov ah, 3Ch
        xor cx, cx
        mov dx, tmpname
        int 21h
        jc bad
        mov bx, ax
        mov ah, 40h
        mov cx, 16
        mov dx, xsrc
        int 21h
        mov ah, 3Eh
        int 21h
        mov ax, 3D00h
        mov dx, tmpname
        int 21h
        jc bad
        mov bx, ax
        push ds
        mov ds, [vsel]
        mov dx, 8000h
        mov cx, 16
        mov ah, 3Fh
        int 21h
        pop ds
        jc bad
        mov ah, 3Eh
        int 21h
        mov ah, 41h
        mov dx, tmpname
        int 21h
        mov dx, 3CEh
        mov ax, 0204h                   ; read map: plane 2
        out dx, ax
        mov es, [vsel]
        mov di, 8000h
        mov si, xsrc
        mov cx, 16
        repe cmpsb
        jne bad
        mov ax, 0003h                   ; text again, for the line that says how it went
        int 10h

; --- protected mode: segments brought in on demand --------------------------------------------
        step s_npdata                   ; a data selector not present: ES loaded after 0Bh's handler
        mov ax, 0203h
        mov bl, 0Bh
        mov cx, cs
        mov dx, exc_np
        int 31h
        jc bad
        call new_sel
        jc bad
        mov [npd], ax
        mov byte [desc + 5], 72h        ; data, DPL 3, not present
        mov bx, [npd]
        call set_desc
        jc bad
        mov es, [npd]
        cmp byte [nphits], 1
        jne bad
        mov ax, [es:probe]
        cmp ax, 0A55Ah
        jne bad

        step s_npcall                   ; a code selector not present, reached by a far CALL
        call new_sel
        jc bad
        mov [npc], ax
        mov byte [desc + 5], 7Ah        ; code, DPL 3, not present
        mov bx, [npc]
        call set_desc
        jc bad
        mov ax, [npc]
        mov [far_to + 2], ax
        mov word [far_to], callee
        mov [spwas], sp
        call far [far_to]
        cmp sp, [spwas]
        jne bad
        cmp byte [nphits], 2
        jne bad
        cmp byte [calls], 1
        jne bad

        step s_npret                    ; ...and by a RETF
        mov bx, [npc]
        call set_desc                   ; not present again
        jc bad
        mov [spwas], sp
        push word [npc]
        push word landed
        retf

landed:                                 ; here through the selector the handler made present
        cmp sp, [spwas]
        jne bad
        cmp byte [nphits], 3
        jne bad
        push word [csel]
        push word back
        retf
back:
        mov dx, m_ok
        mov ah, 9
        int 21h
        mov ax, 4C00h
        int 21h

bad:
        mov dx, m_fail                  ; 09h from protected mode
        mov ah, 9
        int 21h
        mov dx, [cur]
        mov ah, 9
        int 21h
        mov ax, 4C01h
        int 21h

new_sel:                                ; a fresh selector, and desc as this program's segment
        xor ax, ax
        mov cx, 1
        int 31h
        jc .r
        push ax
        mov word [desc], 0FFFFh
        mov ax, [rmseg]
        shl ax, 4
        mov [desc + 2], ax
        mov ax, [rmseg]
        shr ax, 12
        mov [desc + 4], al
        mov byte [desc + 6], 0
        mov byte [desc + 7], 0
        pop ax
        clc
.r:     ret

set_desc:                               ; 000Ch: BX's descriptor from desc
        push es
        push ds
        pop es
        mov di, desc
        mov ax, 000Ch
        int 31h
        pop es
        ret

callee:                                 ; reached through npc
        inc byte [calls]
        retf

int66:
        mov byte [hit66], 1
        iret

exc_np:                                 ; DPMI's frame: ret IP, ret CS, error (the selector), IP, CS, FLAGS, SP, SS
        push bp
        mov bp, sp
        push ds
        push es
        pusha
        mov ds, [cs:dsel]
        inc byte [nphits]
        mov bx, [bp + 6]
        or bx, 3                        ; the error code is the selector without its RPL
        push ds
        pop es
        mov di, got
        mov ax, 000Bh
        int 31h
        mov cl, [got + 5]
        or cl, 80h                      ; present
        mov ch, [got + 6]
        mov ax, 0009h
        int 31h
        popa
        pop es
        pop ds
        pop bp
        retf

; --- data ----------------------------------------------------------------------------------

m_ok     db "PMDOS OK", 13, 10, "$"
m_fail   db "FAILED: $"
s_exec    db "exec resident", 13, 10, "$"
s_held    db "resident holds the host", 13, 10, "$"
s_freed   db "freed ends it", 13, 10, "$"
s_switch  db "switch", 13, 10, "$"
s_vendor  db "MS-DOS extension", 13, 10, "$"
s_psp     db "psp", 13, 10, "$"
s_dta     db "dta from real mode", 13, 10, "$"
s_file    db "file", 13, 10, "$"
s_find    db "find", 13, 10, "$"
s_dta2    db "dta from protected mode", 13, 10, "$"
s_mem     db "dos memory", 13, 10, "$"
s_vec     db "vector", 13, 10, "$"
s_flags   db "indos and sda", 13, 10, "$"
s_cpu     db "processor", 13, 10, "$"
s_pal     db "int 10h palette", 13, 10, "$"
s_vgard   db "read into a vga plane", 13, 10, "$"
s_npdata  db "not present: data", 13, 10, "$"
s_npcall  db "not present: far call", 13, 10, "$"
s_npret   db "not present: retf", 13, 10, "$"
s_msdos  db "MS-DOS", 0
self     db "PMDOS.COM", 0
tmpname  db "PMDOS.TMP", 0
xsrc     db "0123456789ABCDEF"
pblock   dw 0, tail, 0, 0x5C, 0, 0x6C, 0
tail     db 2, " R", 13
probe    dw 0A55Ah
cur      dw s_exec
rmseg    dw 0
hostdata dw 0
dsel     dw 0
csel     dw 0
esel     dw 0
blk      dw 0
npd      dw 0
npc      dw 0
vsel     dw 0
spwas    dw 0
hit66    db 0
nphits   db 0
calls    db 0
entry    dd 0
vendor   dd 0
old66    dd 0
far_to   dd 0
desc     times 8 db 0
got      times 8 db 0
palset   db 12, 34, 56
palget   db 0, 0, 0
dta2     times 64 db 0
