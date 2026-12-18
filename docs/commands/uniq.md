# uniq

**a `/bin` program.**

**Category:** Text processing

## Synopsis

    uniq [OPTION]... [INPUT [OUTPUT]]

## Options

- `-c`, `--count` -- put how many times each line occurred before it.
- `-d`, `--repeated` -- print only lines that occur more than once.
- `-u`, `--unique` -- print only lines that occur once.
- `-i`, `--ignore-case` -- compare without case (ASCII).
- `-f`, `--skip-fields` N -- compare after the first N blank-separated fields.
- `-s`, `--skip-chars` N -- compare after the first N characters (after `-f`).
- `-w`, `--check-chars` N -- compare at most N characters.
- `-z`, `--zero-terminated` -- lines end with NUL, not newline.
- `-h`, `--help` -- the options.

## Description

Writes INPUT (or standard input) to OUTPUT (or standard output) with each
run of equal ADJACENT lines written once -- the first of the run, whole.
Sort first to collapse every repeat:

    sort words.txt | uniq -c | sort -rn | head

Characters for `-s` and `-w` are UTF-8 characters, not bytes.
