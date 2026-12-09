REM The sample music CD: a data track, then two audio tracks in files beside it -- WAVE and MP3, as
REM a .cue a game's CD is kept as names them. userland/utils/w16/cdrom16.c plays them for MSCDEX.
FILE "musicdisc.iso" BINARY
  TRACK 01 MODE1/2048
    INDEX 01 00:00:00
FILE "musicdisc-2.wav" WAVE
  TRACK 02 AUDIO
    PREGAP 00:02:00
    INDEX 01 00:00:00
FILE "musicdisc-3.mp3" MP3
  TRACK 03 AUDIO
    INDEX 01 00:00:00
