@ECHO OFF
REM The batch language, for tools/hostchecks/dos16_hostcheck.py: run as BATCH a b
ECHO start %1 %2
SHIFT
ECHO shifted %1
SET GREET=hi there
ECHO var [%GREET%]
CHILD x
IF ERRORLEVEL 42 ECHO level 42
IF NOT ERRORLEVEL 43 ECHO not 43
IF EXIST CHILD.COM ECHO exists
IF "%1"=="b" ECHO equal
SET N=
:loop
SET N=%N%x
IF NOT %N%==xxx GOTO loop
ECHO loop %N%
FOR %%F IN (a b c) DO ECHO for %%F
CALL SUB arg
ECHO back
ECHO line one> T.TXT
ECHO line two>>T.TXT
TYPE T.TXT | UPCASE
UPCASE < T.TXT > U.TXT
TYPE U.TXT
DEL T.TXT
DEL U.TXT
IF EXIST T.TXT ECHO not deleted
IF EXIST %%PIPE1.$$$ ECHO pipe file left
ECHO done
