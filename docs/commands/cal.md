# cal

**a `/bin` program.**

**Category:** System information

## Synopsis

    cal [OPTION]... [[MONTH] YEAR]

## Options

- `-3`, `--three` -- the month before and the one after too.
- `-y`, `--year` -- the whole year.
- `-w`, `--week` -- number the weeks, whatever the region does.
- `-h`, `--help` -- the options.

## Description

Shows this month, MONTH of YEAR, or all of YEAR, with today marked.

    cal
    cal -3
    cal 2027
    cal jul 2027

MONTH is 1 to 12 or a name, of which three letters are enough. YEAR is
written in full: `cal 26` is the year 26. The day a week starts on and
whether weeks are numbered are the region's (System Settings, Language &
region); the numbers are ISO 8601's.
