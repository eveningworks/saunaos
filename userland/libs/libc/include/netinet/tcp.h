#ifndef ULIB_NETINET_TCP_H
#define ULIB_NETINET_TCP_H

// setsockopt()'s names at level IPPROTO_TCP: keepalive's timing. The rest
// of Linux's list is absent, not stubbed -- TCP_NODELAY among them, as this
// stack sends every write at once.
#define TCP_KEEPIDLE  4  // seconds of silence before the first probe
#define TCP_KEEPINTVL 5  // seconds between probes
#define TCP_KEEPCNT   6  // unanswered probes before the connection is over

#endif
