@ECHO OFF
REM COMMAND.COM's GOTO and IF, as MS-DOS 4.0's TBATCH2.ASM has them, for
REM tools/hostchecks/dos16_hostcheck.py: run in a folder holding SUB\ and nothing named NOPE
GOTO :End
ECHO skipped
:ENDING
ECHO wrong label
  :  end   words after it
ECHO goto end
IF ERRORLEVEL 256 ECHO level 256 wraps
IF NOT NOT ERRORLEVEL 0 ECHO not not
IF abc==ABC ECHO case ignored
IF abc==abc ECHO case kept
IF EXIST SUB ECHO folder found
IF EXIST SUB\NUL ECHO SUB NUL
IF EXIST NOPE\NUL ECHO NOPE NUL
GOTO nowhere
ECHO after missing
