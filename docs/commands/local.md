# local

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    local NAME[=VALUE]...

## Description

Makes a variable the function's own: whatever it was before comes back
when the function returns. Functions it calls see the new value.

    f() { local i=0; ...; }

Without a value it keeps the one it had, as in dash (bash empties it).
Not in POSIX, but in every shell in use. Outside a function it is an
error.

## See also

`tosh` for functions, `unset`.
