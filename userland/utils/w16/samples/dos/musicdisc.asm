;dos: iso
; musicdisc.iso -- the data track of the sample music CD, musicdisc.cue (base/ucue.h): its tracks 2 and 3
; are musicdisc-2.wav (a 440 Hz tone) and musicdisc-3.mp3 (the first-boot music), files beside it. Put
; musicdisc.cue in a DOS window's CD drive and run cdplay.com: MSCDEX plays them (cdrom16.c).
%define VOLUME 'MUSICDISC'
%define TEXT 'This is the sample music CD: its tracks 2 and 3 are music.'
%include "discimg.inc"
