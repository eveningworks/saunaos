;dos: iso
; disc1.iso -- the first of two sample disc images (discimg.inc): README.TXT says which disc it is.
; Drives > D: > Change disc image... puts it in a DOS window's CD drive, and Ctrl+F4 swaps it for
; disc2.iso, the next image in this folder.
%define VOLUME 'DISC_ONE'
%define TEXT 'This is disc one.'
%include "discimg.inc"
