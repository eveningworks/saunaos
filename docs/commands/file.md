# file

**a `/bin` program.**

**Category:** Files and the filesystem

## Synopsis

    file [OPTION]... FILE...

## Options

- `-b`, `--brief` -- do not print the file names.
- `-h`, `--help` -- the options.

## Description

Says what each FILE is, from what is **in** it: a picture named `notes.txt`
is still a picture.

    $ file photo.jpg notes.txt /bin/ls
    photo.jpg: JPEG image, 1920 x 1080
    notes.txt: UTF-8 text
    /bin/ls:   ELF 64-bit program, x86-64, dynamically linked

It knows the pictures, sound and video SaunaOS opens, with their size or
length; programs and libraries, DOS and Windows ones too; scripts and what
runs them; archives, disc images, fonts and PDF; and text by its encoding.
Anything else is `data`. The File Manager's Type column goes by the name
instead, which needs no reading.

Exit status: 0, or 1 when a file could not be read.
