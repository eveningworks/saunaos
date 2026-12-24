# desktop

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    desktop

## Options

- `-h`, `--help` -- what it does.

## Description

Starts the desktop from the console: back to it after Exit to shell, or
for the first time when the computer started in text mode. The console's
shell says so above its first prompt.

    $ desktop
    Starting the desktop...

`init` starts it, as it does at boot, as the account signed in; with nobody
signed in the login screen comes up. On a text boot the graphical target's
services start with it, and the next start of the computer is in text mode
again (`config set system.default_target graphical` changes that). A desktop
that is running already is said and left alone.

It works at the computer itself, and for root from anywhere; from a telnet
session it is refused. Exit status: 0 once the desktop is up or was; 1 when
it could not be started, 2 for a usage error.
