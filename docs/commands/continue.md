# continue

**a shell builtin** — `/bin/tosh` only, not the kernel shell.

**Category:** Shell scripts

## Synopsis

    continue [N]

## Description

Goes on to the next turn of the loop it is in, or of the *N*th one out.

    for f in *; do
        [ -f "$f" ] || continue
        echo "$f"
    done

## See also

`break`.
