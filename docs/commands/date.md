# date

**a `/bin` program.**

**Category:** System information

## Synopsis

    date [OPTION]... [+FORMAT]

## Options

- `-u`, `--utc` -- in UTC, not local time.
- `-d`, `--date` STRING -- show STRING's moment, not now: `@SECONDS`, `YYYY-MM-DD[ HH:MM[:SS]][Z|+HH:MM]` (or with a `T`), `HH:MM[:SS]` today, `now`, `yesterday`, `tomorrow`.
- `-r`, `--reference` FILE -- show when FILE was last changed.
- `-I` -- ISO 8601, the date only; `-ITIMESPEC` is `--iso-8601=TIMESPEC`.
- `--iso-8601` TIMESPEC -- ISO 8601 to `date`, `hours`, `minutes` or `seconds`.
- `-R`, `--rfc-email` -- RFC 5322, as mail headers write it.
- `-h`, `--help` -- the options.

## Description

Prints the date and time, or another moment's, in FORMAT. It only reads
the clock: setting it is `ntpd`'s and System Settings'.

    date                                 # Fri Dec 18 09:39:15 +02 2026
    date +%F                             # 2026-12-18
    date +%V                             # the ISO week
    date -u -Iseconds                    # 2026-12-18T07:39:15+00:00
    date -d @0
    date -d 2026-12-24 +%A
    date -r notes.txt

FORMAT is `strftime`'s -- `%Y %m %d %H %M %S %a %A %b %B %e %j %u %w %p %F
%T %R %D %x %X %r` -- and date's own `%z` (`+0200`), `%:z` (`+02:00`), `%Z`,
`%s` (seconds since 1970), `%N` (nanoseconds), `%V` (the ISO week), `%G` (its
year), `%C`, `%n`, `%t` and `%%`. `%-d` drops the padding.

`%Z` is the offset, `+02`, the way tzdata names a zone with no
abbreviation -- this system keeps a zone's offset and its summer-time rule,
not its abbreviations -- and `UTC` for UTC. A local time that summer time
skips (03:30 on the last Sunday of March in Helsinki) is read an hour
later, and one it shows twice is the first of the two, as libc's `mktime()`
does.
