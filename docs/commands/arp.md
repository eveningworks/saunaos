# arp

**a `/bin` program.**

**Category:** Networking

## Synopsis

    arp [-d ADDRESS]

## Options

- `-d`, `--delete=ADDRESS` -- forget one address, on every card that
  knows it. The next packet to it asks the network again. Only root may:
  `sudo arp -d 10.0.2.2`.
- `-h`, `--help` -- print the options and exit.

## Description

`/bin/arp` lists which machine answers for each address on the local
networks: the kernel's ARP cache. An address on your own network is
reached by a hardware address, and ARP is how one is found -- the kernel
asks everybody, and the machine that has the address answers.

**An address nobody answers for is listed too.** It is the line that
explains a connection ending in `no route to host`: the kernel asked three
times, a second apart, and heard nothing.

Anybody may read the list. Only addresses on a network a card is on are
in it; the rest of the world is reached through the gateway, so the
gateway is what is listed.

## Output

    $ arp
    Address          Hardware address   Card             State
    10.0.2.2         52:55:0a:00:02:02  net-123456       confirmed 4 s ago
    10.0.2.3         52:55:0a:00:02:03  net-123456       confirmed 2 min ago, being checked
    10.0.2.99        -                  net-123456       no answer, asked 5 s ago

- **confirmed** -- when that machine last said so itself. An entry older
  than half a minute is checked the next time it is used, without holding
  the packet up, so there is no need to delete one because it is old.
- **being checked** -- it is old, in use, and has been asked.
- **no answer yet** -- the first request went out less than a second ago.
- **no answer** -- nobody has answered; `asked` is the last time anything
  wanted it.

An empty list prints `no addresses known`.

The exit status is 0, 1 when `-d` found nothing to forget or was refused,
and 2 for a bad argument.

## See also

`ping` to try an address, `netctl` for the cards and their own addresses,
`netlog` for which program connected where.
