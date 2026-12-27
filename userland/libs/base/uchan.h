#ifndef ULIB_UCHAN_H
#define ULIB_UCHAN_H

#include <stdint.h>
#include "base/uchan_page.h"

#ifdef __cplusplus
extern "C" {
#endif

// uchan -- a message channel between two ring-3 processes.
//
// **ASYNCHRONOUS BY DEFAULT.** A send writes a slot and returns; it does
// not wait for the server to look. That is the shape the traffic has --
// almost everything one process tells another is fire-and-forget, and
// making every message a round trip through the scheduler is what makes
// a synchronous transport the wrong one for a per-frame path. Wayland's
// requests are asynchronous for this reason; only an explicit sync
// round-trips. `uchan_call()` is that explicit case.
//
// **NO KERNEL SUPPORT WAS ADDED FOR THIS.** It is shm, a futex and a
// wakeword, all of which exist for their own reasons. See
// base/uchan_page.h for the layout and why there is a ring per client.
//
// A SERVER WAITS ON ITS WAKEWORD, NOT ON A CHANNEL, which is the whole
// point of the wakeword: the same wait also returns when the kernel
// queues a window or input event, so a compositor can serve clients and
// draw without two waits it cannot combine.

// A CONNECTION ID names one ring: what recv returns and reply, send and
// room take. A process's FIRST ring ("<name>.<pid>") is its pid, so a
// server that treats the id as a pid is right for every one-ring client;
// a further ring ("<name>.<pid>.<n>") gets an id from UCHAN_CONN_EXTRA up,
// past any pid (api/scheduler.h's SCHED_PID_MAX). WHO SENT IT is
// uchan_server_peer_pid(), never the id itself -- D-Bus's unique name
// beside its credentials.
#define UCHAN_CONN_EXTRA 0x40000000

// One adopted client ring.
struct uchan_conn {
    struct uchan_ring *ring;
    int                conn;      // its connection id
    int                pid;       // the pid that made it
    uint32_t           sub;       // its number under that pid (0: "<name>.<pid>")
    uint32_t           serial;    // the ring OBJECT's (QUERY_SHM); 0 unknown
    int                replaced;  // scratch for one scan
};

struct uchan_server {
    struct uchan_beacon *beacon;
    // Every adopted ring, GROWN as clients arrive (base/ugrow.h): there is
    // no client limit but memory, and out of memory leaves a new ring for
    // the next scan and logs once.
    struct uchan_conn *c;
    int                count, cap;
    int                warned;       // the out-of-memory line, once
    int                next_extra;   // the next UCHAN_CONN_EXTRA id
    char               name[UCHAN_NAME_MAX];
    unsigned           next;   // round-robin, so one busy client cannot
                                // starve the others
    // The wake word as the last scan began (`scan_valid` once one has):
    // the wait parks against THAT, so a ring that appeared and rang after
    // the scan looked is not slept through -- adopted only next scan, its
    // message is in no ring the wait can check.
    uint32_t           scan_wake;
    int                scan_valid;
    // The last scan dropped a REPLACED ring, whose successor (same name,
    // already holding the client's message) is adopted only by the next
    // scan -- so the wait must not park until that scan has run.
    int                rescan;
    // uchange_shm() as the last whole walk began, or 0 to walk next scan
    // whatever it says: a scan that left something for later (a ring kept
    // or left unadopted) must not be skipped as "nothing changed".
    uint32_t           walked_shm;
};

struct uchan_client {
    struct uchan_beacon *beacon;
    struct uchan_ring   *ring;
    char                 ring_name[32];
    uint32_t             alive_shm;   // uchange_shm() when last found alive, 0 none
    uint32_t             server_uid;  // the account the server ran as when found
};

// --- server ----------------------------------------------------------

// Publishes `name` as a beacon and registers its wake word with the
// kernel, so a client's wake and a window event arrive through the same
// wait. Returns 0, or -1 (the name is taken, or out of memory).
//
// **A NAME HAS NO DOT**, and both ends refuse one: a client's ring is
// "<name>.<pid>[.<n>]", and the client finds its server again by the part
// before the first dot (uchan_client_server_alive()) -- "wv.24" would
// look for a beacon "wv" and find its live server dead.
int uchan_server_open(struct uchan_server *s, const char *name);

// Adopts any client ring that has appeared and drops any whose client
// has gone. Free when the shm namespace has not moved since the last walk
// (base/uchange.h); otherwise it walks QUERY_SHM and opens each ring by name.
//
// **RETURNS HOW MANY CLIENTS DEPARTED**, and writes their connection ids
// into `gone` (at most `gone_cap`; pass NULL to ignore them). A server that
// holds state per client needs this: a dead client's name stops
// resolving, and if the slot is reclaimed silently, whatever that
// client owned is left with nothing to retire it. The compositor's
// windows are exactly that.
int uchan_server_scan(struct uchan_server *s, int *gone, int gone_cap);

// The next message from any client, round-robin. Returns the sending
// CONNECTION and fills at most `cap` bytes of `out`, or 0 when every ring
// is empty.
//
// **`cap` IS NOT OPTIONAL AND IS NOT THE SLOT SIZE.** A slot is
// UCHAN_SLOT_BYTES and a message struct is usually smaller; a version of
// this that copied a whole slot regardless wrote past every caller's
// buffer, which the ring-3 stack canary caught as a compositor exiting
// with code 2 the instant a client connected. Sized here so a protocol
// whose messages are 40 bytes cannot be handed 64.
int uchan_server_recv(struct uchan_server *s, void *out, unsigned long cap);

// The pid that made connection `conn`'s ring -- what a server checks a
// sender's identity by (base/upeer.h). 0 for no such connection.
int uchan_server_peer_pid(const struct uchan_server *s, int conn);

// Connection `conn`'s ring name ("<name>.<pid>[.<n>]") into `out`: what a
// layer above names its own objects after (base/ubulk.h). 0 if none.
int uchan_server_ring_name(const struct uchan_server *s, int conn, char *out, unsigned long cap);

// Answers the message just received from `conn`. Optional -- only the
// messages that ask for one. `len` bytes are sent and the rest of the
// slot is zeroed, so a reader asking for more sees zeros rather than
// whatever the last message left.
void uchan_server_reply(struct uchan_server *s, int conn, const void *msg,
                        unsigned long len);

// Parks until a client sends, the kernel queues an event, or `timeout_ms`
// passes. Returns immediately if anything is already waiting.
void uchan_server_wait(struct uchan_server *s, int timeout_ms);

void uchan_server_close(struct uchan_server *s);

// Connection `conn`'s UCHAN_KEEP_BYTES for the next server
// (base/uchan_page.h), or NULL for no such connection.
void *uchan_server_keep(const struct uchan_server *s, int conn);

// --- server -> client: the inbox -------------------------------------
//
// The other direction, on the same ring. Asynchronous like a send:
// the server writes a slot and wakes the client. A compositor's events
// ride this, which is the Wayland shape -- one connection per client,
// carrying both ways, and the kernel in neither.

// Queues one message (at most UCHAN_IN_BYTES) for `conn` and wakes it.
// Returns 0, or -1 when `conn` has no ring or its inbox is FULL -- a
// real outcome, since the server cannot evict what the client has not
// read: drop the message, or keep it and try again next frame
// (uchan_server_room() says which is coming).
int uchan_server_send(struct uchan_server *s, int conn, const void *msg,
                      unsigned long len);

// Free inbox slots for `conn`; 0 for one with no ring.
int uchan_server_room(struct uchan_server *s, int conn);

// --- client ----------------------------------------------------------

// Finds `name`'s beacon and publishes a NEW ring of this process's -- a
// process may hold several to one server (the desktop's privd agent
// beside its own privd calls), each its own connection. Returns 0, or
// -1 when there is no server -- which a caller must report rather than
// treat as success, the same rule media/uclip.h states.
//
// **THE KERNEL VOUCHES FOR THE SERVER, NOT THE BEACON**: a beacon whose
// `server_pid` is not the pid that created it is refused (SHM_FROM), so
// a process cannot publish a beacon that sends clients' rings to
// somebody else. Each side checks the other: a server adopts a ring only
// from the pid in its name.
int uchan_client_open(struct uchan_client *c, const char *name);

// The same, accepting only a server that IS `pid` -- what a client that
// knows who started it says (a page's engine: the app that spawned it).
int uchan_client_open_from(struct uchan_client *c, const char *name, int pid);

// Queues one message (UCHAN_SLOT_BYTES) and wakes the server. Returns 0,
// or -1 if the ring is FULL -- which is a real outcome, not an error to
// swallow: a server that has stopped draining is exactly what a client
// needs to find out about.
int uchan_send(struct uchan_client *c, const void *msg, unsigned long len);

// The same, WAITING for room while the ring is full -- up to `timeout_ms`,
// and only while the server is alive. What a client that sends a burst
// wants: Xlib blocks on a full output buffer and a Wayland client waits
// for its socket, rather than dropping the request. -1 when it gave up.
int uchan_send_wait(struct uchan_client *c, const void *msg, unsigned long len, int timeout_ms);

// Send, then wait for the server's answer. The explicit round trip, for
// the few messages that have one. Returns 0, or -1 on timeout.
int uchan_call(struct uchan_client *c, const void *msg, unsigned long len,
               void *reply, unsigned long reply_cap, int timeout_ms);

void uchan_client_close(struct uchan_client *c);

// THE SERVER DIED AND ANOTHER HAS TAKEN ITS NAME: the same ring, emptied
// both ways and granted to the new one. 0, or -1 while there is no new
// server (ask again). The ring keeps its address and its memory, so another
// thread may kick it throughout and `keep` is there for the new server.
// Only once uchan_client_server_alive() has said the old one is gone.
int uchan_client_reopen(struct uchan_client *c);

// The ring's `keep` bytes (base/uchan_page.h), NULL with no ring.
void *uchan_client_keep(const struct uchan_client *c);

// The next inbox message, at most `cap` bytes into `out`. 1 if one was
// copied, 0 when the inbox is empty.
int uchan_client_recv(struct uchan_client *c, void *out, unsigned long cap);

// How many inbox messages are waiting.
int uchan_client_pending(const struct uchan_client *c);

// Parks until the inbox has something, another thread kicks, or
// `timeout_ms` passes -- and returns at once if it already has
// something. `timeout_ms` <= 0 does not park at all (the futex reads 0
// as NO deadline, and a caller that meant "do not wait" would park
// until somebody happened to send).
void uchan_client_wait(struct uchan_client *c, int timeout_ms);

// For a loop another thread kicks. A kick leaves nothing in the inbox, so
// one landing after the loop looked for the other thread's work and before
// the park above would be slept through: take uchan_client_mark() BEFORE
// looking, and this park returns at once if anything has moved since.
uint32_t uchan_client_mark(const struct uchan_client *c);
void uchan_client_wait_since(struct uchan_client *c, uint32_t mark, int timeout_ms);

// Wakes a thread parked in uchan_client_wait() from ANOTHER thread of
// the same process. The one thing a worker may do to the loop.
void uchan_client_kick(struct uchan_client *c);

// Messages the server could not fit since the ring was opened.
uint32_t uchan_client_dropped(const struct uchan_client *c);

// Is the server this ring was opened against still there? Its beacon
// is unlinked when it dies and re-made by a successor with a new pid,
// so "the name resolves" is not enough: the pid has to be the one the
// ring was granted to. Free while the shm namespace has not moved since
// the server was last found alive (base/uchange.h); otherwise it opens the
// beacon by name.
int uchan_client_server_alive(struct uchan_client *c);

#ifdef __cplusplus
}
#endif

#endif
