; cbnotify.asm -- what a drop-down combo box tells its dialog, key by key and click by click, and where
; its open list lies. Each step SENDS its message to the window with the focus (the box, or its edit)
; or to the open list, found by the point under the box, so no keyboard
; is needed. Enter and Esc go through IsDialogMessage, which is what shuts a list on 3.11: sent to the
; box itself they do nothing.
;
; CBNOTIFY.INI gets a section a box -- [List] a CBS_DROPDOWNLIST, [Drop] a CBS_DROPDOWN, [Simple] a
; CBS_SIMPLE -- of four items, the second selected. Under each step's name: two characters a notification -- its CBN_* code
; in hex, then the selection as it came; # and the button's id for the dialog's OK or Cancel -- and
; after a dash the selection once the step is done. 0 is Enter with the list shut, then:
;   1 Alt+Down, Down, Enter -- the list stays open -- and F4    2 F4 twice, nothing moved
;   3 Down, Esc, then Alt+Up    4 Up and Down while shut    5 Down at the last item
;   6 opened, Up, and CB_SHOWDROPDOWN hides it, shows it and (7) hides it
;   8 the first item clicked    9 and again, the same one
;   A opened with the button, Down, then the focus leaves    B it comes back and leaves the shut box
;   C an item pressed, the mouse taken off the list and let go    D the button pressed, the mouse slid
;   over two items and let go    E the same, let go off the list
; Geom is the open list against the box: how far its left and right edges lie past the box's, and the
; gap under the box, a byte each. [Size] is a CW_USEDEFAULT main window's width and height: Plain, or
; with anything on the command line Aligned, its class CS_BYTEALIGNCLIENT. w16_gui_test.py's `combo_notify` holds what 3.11 answered.
;
; Build: tools/gen/gen_ne.py.
;
;w16: module CBNOTIFY
;w16: description Combo box notification test
;w16: segment 1 code
;w16: segment 2 data
;w16: autodata 2
;w16: stack 4096
;w16: heap 1024
;w16: dialog 100 20 20 240 90 0x90c80080 "Combo notes"
;w16: control 100 EDIT 104 8 4 60 12 0x50810080 ""
;w16: control 100 COMBOBOX 100 8 24 60 60 0x50210003 ""
;w16: control 100 COMBOBOX 101 84 24 60 60 0x50210002 ""
;w16: control 100 COMBOBOX 102 160 24 60 60 0x50210001 ""

%include "ne16.inc"

%define WM_INITDIALOG 0x0110
%define WM_COMMAND    0x0111
%define CW_USEDEFAULT 0x8000
%define WS_OVERLAPPEDWINDOW 0x00CF0000
%define CS_BYTEALIGNCLIENT 0x1000
%define CB_ADDSTRING  0x0403
%define CB_GETCURSEL  0x0407
%define CB_SETCURSEL  0x040E

W16_SEGMENT 1

start:
    W16_CALL "KERNEL", 91           ; InitTask
    or ax, ax
    jz fail
    mov [hInstance], di
.blank:                             ; ES:BX the command line: anything on it asks for the aligned class
    mov al, [es:bx]
    inc bx
    cmp al, ' '
    je .blank
    ja .asked
    jmp .plain
.asked:
    mov word [wc], CS_BYTEALIGNCLIENT
    mov word [key_sizep], key_aligned
.plain:
    push word 0
    W16_CALL "KERNEL", 30           ; WaitEvent(0)
    push word [hInstance]
    W16_CALL "USER", 5              ; InitApp
    push word [hInstance]           ; CreateDialog(hInst, MAKEINTRESOURCE(100), 0, DlgProc)
    push word 0
    push word 100
    push word 0
    push word [dlgproc_ptr + 2]
    push word [dlgproc_ptr]
    W16_CALL "USER", 89
    or ax, ax
    jz fail
    mov [hdlg], ax
    call drain
    mov word [app], app_list
    mov word [boxid], 100
    call run_box
    mov word [app], app_drop
    mov word [boxid], 101
    call run_box
    mov word [app], app_simple
    mov word [boxid], 102
    call run_box
    push word [hdlg]
    W16_CALL "USER", 53             ; DestroyWindow
    call default_size
    mov si, key_done                ; last: every answer is in
    mov di, one_t
    call ini_write
    mov ax, 0x4C00
    int 0x21
fail:
    mov ax, 0x4C01
    int 0x21

; A main window of the default size, its width and height to [Size].
default_size:
    mov ax, [hInstance]
    mov [wc_hInstance], ax
    push ds
    push word wc
    W16_CALL "USER", 57             ; RegisterClass
    push ds
    push word classname
    push ds
    push word classname
    push word WS_OVERLAPPEDWINDOW >> 16
    push word WS_OVERLAPPEDWINDOW & 0xFFFF
    push word CW_USEDEFAULT
    push word 0
    push word CW_USEDEFAULT
    push word 0
    push word 0
    push word 0
    push word [hInstance]
    push word 0
    push word 0
    W16_CALL "USER", 41             ; CreateWindow
    push ax
    push ax
    push ds
    push word rcl
    W16_CALL "USER", 32             ; GetWindowRect
    mov di, logbuf
    mov bx, [rcl + 4]
    sub bx, [rcl]
    mov al, bh
    call hex2
    mov al, bl
    call hex2
    mov bx, [rcl + 6]
    sub bx, [rcl + 2]
    mov al, bh
    call hex2
    mov al, bl
    call hex2
    mov byte [di], 0
    mov word [app], app_size
    mov si, [key_sizep]
    mov di, logbuf
    call ini_write
    W16_CALL "USER", 53             ; DestroyWindow
    ret

; Every step on the box [boxid], its answers to the section [app].
run_box:
    push word [hdlg]
    push word [boxid]
    W16_CALL "USER", 91             ; GetDlgItem
    mov [hbox], ax
    mov byte [item_t], 'a'
.fill:
    push word [hbox]
    push word CB_ADDSTRING
    push word 0
    push ds
    push word item_t
    W16_CALL "USER", 111            ; SendMessage
    inc byte [item_t]
    cmp byte [item_t], 'e'
    jb .fill
    push word [hbox]
    push word CB_SETCURSEL
    push word 1
    push word 0
    push word 0
    W16_CALL "USER", 111
    push word [hbox]
    W16_CALL "USER", 22             ; SetFocus
    call drain
    mov si, steps
.step:
    cmp word [si], 0
    je .end
    mov word [logp], logbuf
    cmp word [si + 2], 6
    je .mouse
    cmp word [si + 2], 4
    ja .back
    je .box
    cmp word [si + 2], 2
    ja .key
    je .blur
    cmp word [si + 2], 1
    je .list
    push si
    W16_CALL "USER", 23             ; GetFocus: the box, or its edit
    pop si
    jmp .send
.list:
    push si
    call find_list
    pop si
.send:
    push si
    push ax
    push word [si + 4]
    push word [si + 6]
    push word [si + 10]
    push word [si + 8]
    W16_CALL "USER", 111            ; SendMessage(target, msg, wp, lp)
    pop si
    jmp .sent
.box:
    mov ax, [hbox]
    jmp .send
.mouse:                             ; as the mouse would: to the capture, else the window at the point,
    push si                         ; which is given in the box's coordinates
    mov ax, [si + 8]
    mov [rcl], ax
    mov ax, [si + 10]
    mov [rcl + 2], ax
    push word [hbox]
    push ds
    push word rcl
    W16_CALL "USER", 28             ; ClientToScreen
    W16_CALL "USER", 236            ; GetCapture
    or ax, ax
    jnz .caught
    push word [rcl + 2]
    push word [rcl]
    W16_CALL "USER", 30             ; WindowFromPoint
.caught:
    push ax
    push ax
    push ds
    push word rcl
    W16_CALL "USER", 29             ; ScreenToClient
    pop ax
    pop si
    push si
    push ax
    push word [si + 4]
    push word [si + 6]
    push word [rcl + 2]
    push word [rcl]
    W16_CALL "USER", 111
    pop si
    jmp .sent
.back:
    push si
    push word [hbox]
    W16_CALL "USER", 22             ; SetFocus: the box again
    pop si
    jmp .sent
.key:
    push si
    W16_CALL "USER", 23
    pop si
    mov [msg], ax                   ; a MSG as GetMessage would give it
    mov ax, [si + 4]
    mov [msg + 2], ax
    mov ax, [si + 6]
    mov [msg + 4], ax
    mov ax, [si + 8]
    mov [msg + 6], ax
    mov ax, [si + 10]
    mov [msg + 8], ax
    push si
    push word [hdlg]
    push ds
    push word msg
    W16_CALL "USER", 90             ; IsDialogMessage
    pop si
    jmp .sent
.blur:
    push si
    push word [hdlg]
    push word 104
    W16_CALL "USER", 91
    push ax
    W16_CALL "USER", 22             ; SetFocus: the edit beside them
    pop si
.sent:
    push si
    call drain
    mov di, [logp]
    mov byte [di], '-'
    inc di
    call cursel
    mov byte [di], 0
    pop si
    push si
    mov si, [si]
    mov di, logbuf
    call ini_write
    pop si
    cmp si, steps + 12              ; the second step opened it: where the list is
    jne .next
    push si
    call geometry
    pop si
.next:
    add si, 12
    jmp .step
.end:
    ret

; AX = the list: the window 10 across the box and 6 under it.
find_list:
    push word [hbox]
    push ds
    push word rcb
    W16_CALL "USER", 32             ; GetWindowRect
    mov ax, [rcb + 6]
    add ax, 6
    cmp word [boxid], 102           ; a CBS_SIMPLE's list is inside its rect, under the edit
    jne .y
    mov ax, [rcb + 2]
    add ax, 40
.y:
    push ax
    mov ax, [rcb]
    add ax, 10
    push ax
    W16_CALL "USER", 30             ; WindowFromPoint
    ret

; The open list against the box, to Geom.
geometry:
    push word [hbox]
    push ds
    push word rcb
    W16_CALL "USER", 32             ; GetWindowRect
    call find_list
    push ax
    push ds
    push word rcl
    W16_CALL "USER", 32
    mov di, logbuf
    mov ax, [rcl]
    sub ax, [rcb]
    call hex2
    mov ax, [rcl + 4]
    sub ax, [rcb + 4]
    call hex2
    mov ax, [rcl + 2]
    sub ax, [rcb + 6]
    call hex2
    mov byte [di], 0
    mov si, key_geom
    mov di, logbuf
    call ini_write
    ret

; The box's selection as one digit at DS:DI ('-' none), DI moved on.
cursel:
    push di
    push word [hbox]
    push word CB_GETCURSEL
    push word 0
    push word 0
    push word 0
    W16_CALL "USER", 111
    pop di
    add al, '0'
    cmp al, '0'
    jae .put
    mov al, '-'                     ; LB_ERR: none
.put:
    mov [di], al
    inc di
    ret

; Every message waiting taken and dispatched.
drain:
    push ds
    push word msg
    push word 0
    push word 0
    push word 0
    push word 1
    W16_CALL "USER", 109            ; PeekMessage(&msg, 0, 0, 0, PM_REMOVE)
    or ax, ax
    jz .end
    push ds
    push word msg
    W16_CALL "USER", 114            ; DispatchMessage
    jmp drain
.end:
    ret

; AL as two hex digits at DS:DI, DI moved on.
hex2:
    mov ah, al
    shr al, 4
    call hex1
    mov al, ah
hex1:
    and al, 0xF
    add al, '0'
    cmp al, '9'
    jbe .s
    add al, 7
.s:
    mov [di], al
    inc di
    ret

; WritePrivateProfileString([app], SI, DI, "CBNOTIFY.INI")
ini_write:
    push ds
    push word [app]
    push ds
    push si
    push ds
    push di
    push ds
    push word ini_file
    W16_CALL "KERNEL", 129
    ret

; LONG FAR PASCAL WndProc: DefWindowProc
wndproc:
    push bp
    mov bp, sp
    push ds
    mov ds, ax
    push word [bp+14]
    push word [bp+12]
    push word [bp+10]
    push word [bp+8]
    push word [bp+6]
    W16_CALL "USER", 107
    pop ds
    pop bp
    retf 10

; BOOL FAR PASCAL DlgProc: TRUE to WM_INITDIALOG; the box's notifications logged.
dlgproc:
    push bp
    mov bp, sp
    push ds
    push si
    push di
    mov ds, ax
    xor ax, ax
    cmp word [bp+12], WM_INITDIALOG
    jne .command
    inc ax
    jmp .ret
.command:
    cmp word [bp+12], WM_COMMAND
    jne .ret
    mov bx, [bp+10]
    mov di, [logp]
    cmp di, logend
    jae .zero
    cmp bx, 2
    ja .box
    mov byte [di], '#'
    inc di
    mov al, bl
    call hex1
    mov [logp], di
    jmp .zero
.box:
    cmp bx, [boxid]
    jne .zero
    mov ax, [bp+8]                  ; HIWORD(lParam): the code
    call hex1
    call cursel
    mov [logp], di
.zero:
    xor ax, ax
.ret:
    xor dx, dx
    pop di
    pop si
    pop ds
    pop bp
    retf 10

W16_ENTRY start
W16_EXPORT 1, "DLGPROC", dlgproc
W16_EXPORT 2, "WNDPROC", wndproc

W16_SEGMENT 2

    times 16 db 0

hInstance:  dw 0
hdlg:       dw 0
hbox:       dw 0
boxid:      dw 0
app:        dw app_list
logp:       dw logbuf
rcb:        dw 0, 0, 0, 0
rcl:        dw 0, 0, 0, 0
msg:        dw 0, 0, 0
            dd 0, 0
            dw 0, 0
dlgproc_ptr: W16_FARPTR dlgproc, 1
wc:         dw 0
            W16_FARPTR wndproc, 1
            dw 0, 0
wc_hInstance: dw 0, 0, 0, 0
            dd 0
            W16_FARPTR classname, 2
key_sizep:  dw key_plain

; A step: its key in the INI; 0 to the focus, 1 to the open list, 2 the focus leaves, 3 to the focus by IsDialogMessage, 4 to the box,
; 5 the focus returns, 6 the mouse at a point of the box's; message, wParam, lParam.
steps:
    dw k_Enter0, 3, 0x0100, 0x0D, 1, 0x001C
    dw k_Open1, 0, 0x0104, 0x28, 1, 0x2150
    dw k_Down1, 0, 0x0100, 0x28, 1, 0x0150
    dw k_Enter1, 3, 0x0100, 0x0D, 1, 0x001C
    dw k_Shut1, 0, 0x0100, 0x73, 1, 0x003E
    dw k_Open2, 0, 0x0100, 0x73, 1, 0x003E
    dw k_Shut2, 0, 0x0100, 0x73, 1, 0x003E
    dw k_Open3, 0, 0x0104, 0x28, 1, 0x2150
    dw k_Down3, 0, 0x0100, 0x28, 1, 0x0150
    dw k_Esc3, 3, 0x0100, 0x1B, 1, 0x0001
    dw k_Shut3, 0, 0x0104, 0x26, 1, 0x2148
    dw k_Up4, 0, 0x0100, 0x26, 1, 0x0148
    dw k_Down4, 0, 0x0100, 0x28, 1, 0x0150
    dw k_Down5, 0, 0x0100, 0x28, 1, 0x0150
    dw k_Open6, 0, 0x0104, 0x28, 1, 0x2150
    dw k_Up6, 0, 0x0100, 0x26, 1, 0x0148
    dw k_Hide6, 4, 0x040F, 0x00, 0, 0x0000
    dw k_Show6, 4, 0x040F, 0x01, 0, 0x0000
    dw k_Hide7, 4, 0x040F, 0x00, 0, 0x0000
    dw k_Open8, 0, 0x0104, 0x28, 1, 0x2150
    dw k_Press8, 1, 0x0201, 0x01, 10, 0x0004
    dw k_Let8, 1, 0x0202, 0x00, 10, 0x0004
    dw k_Open9, 0, 0x0104, 0x28, 1, 0x2150
    dw k_Press9, 1, 0x0201, 0x01, 10, 0x0004
    dw k_Let9, 1, 0x0202, 0x00, 10, 0x0004
    dw k_ButtonA, 4, 0x0201, 0x01, 110, 0x0005
    dw k_LetA, 4, 0x0202, 0x00, 110, 0x0005
    dw k_DownA, 0, 0x0100, 0x28, 1, 0x0150
    dw k_BlurA, 2, 0x0000, 0x00, 0, 0x0000
    dw k_BackB, 5, 0x0000, 0x00, 0, 0x0000
    dw k_BlurB, 2, 0x0000, 0x00, 0, 0x0000
    dw k_BackC, 5, 0x0000, 0x00, 0, 0x0000
    dw k_OpenC, 0, 0x0104, 0x28, 1, 0x2150
    dw k_PressC, 6, 0x0201, 0x01, 10, 0x001E
    dw k_OutC, 6, 0x0200, 0x01, 300, 0x001E
    dw k_LetC, 6, 0x0202, 0x00, 300, 0x001E
    dw k_ShutC, 4, 0x040F, 0x00, 0, 0x0000
    dw k_ButtonD, 4, 0x0201, 0x01, 110, 0x0005
    dw k_MoveD, 6, 0x0200, 0x01, 10, 0x001E
    dw k_NextD, 6, 0x0200, 0x01, 10, 0x002E
    dw k_LetD, 6, 0x0202, 0x00, 10, 0x002E
    dw k_ShutD, 4, 0x040F, 0x00, 0, 0x0000
    dw k_ButtonE, 4, 0x0201, 0x01, 110, 0x0005
    dw k_HeldE, 6, 0x0200, 0x01, 10, 0x001E
    dw k_OutE, 6, 0x0200, 0x01, 300, 0x001E
    dw k_LetE, 6, 0x0202, 0x00, 300, 0x001E
    dw k_ShutE, 4, 0x040F, 0x00, 0, 0x0000
    dw 0

k_Enter0:     db "Enter0", 0
k_Open1:      db "Open1", 0
k_Down1:      db "Down1", 0
k_Enter1:     db "Enter1", 0
k_Shut1:      db "Shut1", 0
k_Open2:      db "Open2", 0
k_Shut2:      db "Shut2", 0
k_Open3:      db "Open3", 0
k_Down3:      db "Down3", 0
k_Esc3:       db "Esc3", 0
k_Shut3:      db "Shut3", 0
k_Up4:        db "Up4", 0
k_Down4:      db "Down4", 0
k_Down5:      db "Down5", 0
k_Open6:      db "Open6", 0
k_Up6:        db "Up6", 0
k_Hide6:      db "Hide6", 0
k_Show6:      db "Show6", 0
k_Hide7:      db "Hide7", 0
k_Open8:      db "Open8", 0
k_Press8:     db "Press8", 0
k_Let8:       db "Let8", 0
k_Open9:      db "Open9", 0
k_Press9:     db "Press9", 0
k_Let9:       db "Let9", 0
k_ButtonA:    db "ButtonA", 0
k_LetA:       db "LetA", 0
k_DownA:      db "DownA", 0
k_BlurA:      db "BlurA", 0
k_BackB:      db "BackB", 0
k_BlurB:      db "BlurB", 0
k_BackC:      db "BackC", 0
k_OpenC:      db "OpenC", 0
k_PressC:     db "PressC", 0
k_OutC:       db "OutC", 0
k_LetC:       db "LetC", 0
k_ShutC:      db "ShutC", 0
k_ButtonD:    db "ButtonD", 0
k_MoveD:      db "MoveD", 0
k_NextD:      db "NextD", 0
k_LetD:       db "LetD", 0
k_ShutD:      db "ShutD", 0
k_ButtonE:    db "ButtonE", 0
k_HeldE:      db "HeldE", 0
k_OutE:       db "OutE", 0
k_LetE:       db "LetE", 0
k_ShutE:      db "ShutE", 0

app_list:   db "List", 0
app_drop:   db "Drop", 0
app_simple: db "Simple", 0
app_size:   db "Size", 0
key_plain:  db "Plain", 0
key_aligned: db "Aligned", 0
classname:  db "ComboNotes", 0
key_geom:   db "Geom", 0
key_done:   db "Done", 0
one_t:      db "1", 0
item_t:     db "a item", 0
ini_file:   db "CBNOTIFY.INI", 0
logbuf:     times 60 db 0
logend:     times 8 db 0
