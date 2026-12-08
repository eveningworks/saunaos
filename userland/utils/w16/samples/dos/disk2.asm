;dos: img
; disk2.img -- the second of two sample floppy images (floppyimg.inc): README.TXT says which disk it is.
; Drives > A: > Change floppy image... puts it in a DOS window's floppy drive, and Ctrl+F4 swaps it for
; disk1.img, the image after it (Ctrl+F4 wraps round).
%define VOLUME 'DISK_TWO'
%define TEXT 'This is disk two.'
%include "floppyimg.inc"
