# hostname

**a `/bin` program.**

**Category:** System information

## Synopsis

    hostname [NAME]

## Options

- `-h`, `--help` -- the options.

## Description

Prints this computer's name, or changes it to NAME.

    hostname
    hostname sauna

NAME is letters, digits and hyphens, up to 63, not starting or ending with a
hyphen. Changing it asks for an administrator, as `config set` does -- it is
the setting `system.hostname`, so unlike Linux's `hostname` the name is kept
over a restart ([`config`](config.md)).
