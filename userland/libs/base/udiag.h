#ifndef ULIB_UDIAG_H
#define ULIB_UDIAG_H

#ifdef __cplusplus
extern "C" {
#endif

// A client of the diagnostic registry (abi/diag_abi.h): one command line
// to a provider by NAME -- `gui` is the desktop, `snd` soundd -- and its
// whole reply. The kernel POSTS the command and answers PENDING at once,
// so the wait is here, in the caller's ring: 2 ms a turn for up to 2 s.

#define UDIAG_OK       0
#define UDIAG_BUSY     1   // another diagnostic is in flight: the channel is one slot
#define UDIAG_NONE     2   // no provider holds that name
#define UDIAG_TIMEOUT  3   // it was asked and did not answer
#define UDIAG_GONE     4   // it stopped answering half-way through a reply
#define UDIAG_UNKNOWN  5   // it did not recognise the command
#define UDIAG_TOOLONG  6   // the line is past DIAG_CMD_LEN - 1 bytes; nothing was sent
#define UDIAG_NOMEM    7

// Asks provider `name` the command `line`. On UDIAG_OK *reply is a
// malloc'd, NUL-terminated string (free() it), possibly empty -- a
// command that legitimately prints nothing; on anything else it is NULL.
// A line too long is REFUSED, never cut: a cut `spawn` line runs a
// different command.
int udiag_ask(const char *name, const char *line, char **reply);

#ifdef __cplusplus
}
#endif

#endif
