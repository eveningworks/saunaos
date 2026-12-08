;dos: iso
; disc2.iso -- the second sample disc image (discimg.inc): the same README.TXT, other words, so a
; program reading it sees the swap.
%define VOLUME 'DISC_TWO'
%define TEXT 'This is disc two.'
%include "discimg.inc"
