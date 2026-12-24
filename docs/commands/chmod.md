# chmod

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    chmod [OPTION]... MODE[,MODE]... FILE...
    chmod [OPTION]... OCTAL-MODE FILE...
    chmod [OPTION]... --reference=RFILE FILE...

## Options

- `-R`, `--recursive` -- change folders and everything in them.
- `-v`, `--verbose` -- say what was done to each file.
- `-c`, `--changes` -- like -v, but only for files that changed.
- `-f`, `--silent` -- say nothing about files that could not be changed.
- `--quiet` -- the same as -f.
- `--reference` RFILE -- give each FILE RFILE's mode instead of a MODE.
- `-h`, `--help` -- the options.

## Description

Changes the permission bits of each FILE, GNU coreutils' way.

    chmod u+x run.sh
    chmod -R a+rX share
    chmod go-w,o+t /srv/drop
    chmod 644 notes.txt

**MODE is octal** (`755`, one to four digits, or more with leading zeros)
**or symbolic**: a list of clauses joined by commas, each
`[ugoa]*` (who: user, group, others, all) then one or more of `+`, `-`
or `=` with permissions `rwxXst` -- or with one class to copy (`g=u`).
`X` is execute for a folder, or for a file that already has an execute
bit, so `a+rX` opens a tree up without making every file runnable. `s` is
set-user-ID and set-group-ID, `t` the sticky bit. A MODE may start with
`-` (`chmod -w f`); it is not read as an option.

**A clause with no who (`+x`, `-w`, `=r`) is limited by the umask**, as
POSIX says: with the usual 022, `chmod +w f` gives write to the owner
only. Name the class (`a+w`) to change them all.

**A folder keeps its set-user-ID and set-group-ID bits** through an
octal MODE of four digits or fewer and through `=` that does not name `s`
-- they decide the owner and group of what is made in it. `g-s`, or five
octal digits (`00755`), clears them. GNU's rule.

`-R` changes a folder before its contents and neither changes nor follows
a symlink it finds; `-v` says `mode of 'f' changed from 0644 (rw-r--r--)
to 0755 (rwxr-xr-x)` or `retained as`, `-c` only the first. A file
whose mode would not change is not written.

**A MODE that is neither form is REFUSED**, not guessed at -- `chmod 8 f`,
`chmod u f` and `chmod u+q f` say `invalid mode` and exit 1. Exit status
is 1 if any file could not be changed, as GNU's.

The grammar is `base/umode.h`, which `mkdir -m` shares.

**Only the file's owner, or root, may change its mode** (`EPERM`
otherwise, `docs/design/users-design.md`, stage C). The mode of `/` is kept on the
disk. Any other mount point's is its mount's, in memory until it is
unmounted -- what makes `/tmp` 1777.

**A system folder others may not enter stops everything but root**, the
desktop included. Each boot adds the missing `r` and `x` back to `/`, `/bin`,
`/lib` and `/usr` ([`owners`](owners.md)), and [`rescue perms
repair`](rescue.md) does it from the kernel shell when no program runs.

**The type bits are ignored.** POSIX says chmod changes permissions, and
one that could turn a file into a directory would be a corruption
primitive rather than a convenience — so passing a whole `st_mode` back
does what you meant.

**Not every filesystem can store a mode.** TFS3 and ramfs can
(`FS_CAP_MODE`); FAT32, exFAT and ISO 9660 cannot, and say so rather than
failing vaguely:

    chmod: /boot/x: this filesystem stores no permission bits

`stat` shows whether a mode came off the disk or is the default for the
type.

## Why it exists

Until this existed, a file was created with the default for its type and
stayed there forever — which made the permission bits a seeded constant
rather than a fact about the file. That was not merely incomplete: on
real hardware it made `dash` unable to run any external command, because
files written by `remote.py sync` go through the kernel at the default
mode and dash's exec path refuses a file with no execute bit. See
`kernel/fs/tfs3_internal.h`'s `T3_MODE_DEFAULT` for the measurement.
