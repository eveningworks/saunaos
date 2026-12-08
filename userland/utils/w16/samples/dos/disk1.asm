;dos: img
; disk1.img -- the first of two sample floppy images (floppyimg.inc): README.TXT says which disk it is.
; Drives > A: > Change floppy image... puts it in a DOS window's floppy drive, and Ctrl+F4 swaps it for
; disk2.img, the next image in this folder.
%define VOLUME 'DISK_ONE'
%define TEXT 'This is disk one.'
%include "floppyimg.inc"
