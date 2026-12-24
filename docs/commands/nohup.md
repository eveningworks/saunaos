# nohup

**a `/bin` program.**

**Category:** Processes and programs

## Synopsis

    nohup COMMAND [ARGUMENT]...

## Options

- `-h`, `--help` -- the options.

## Description

Runs COMMAND so that it goes on when the terminal it was started from is
closed: `HUP`, the signal a closing terminal sends, is ignored, and nothing
of COMMAND's is left on the terminal. Its input is `/dev/null`; output that
would go to the terminal is appended to `nohup.out` in the current folder,
or in the home folder when that cannot be written.

    nohup make all &
    nohup wget http://host/big.iso > get.log &

`&` is the shell's, and gives the prompt back at once.

Exit status: COMMAND's; 125 when nohup itself failed, 126 when COMMAND
cannot run, 127 when it is not found.
