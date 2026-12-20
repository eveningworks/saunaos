// See udiag.h.
#include "base/udiag.h"
#include "rt/sys.h"
#include "diag_abi.h"
#include "syscall_abi.h"   // SYS_DIAG
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define POLL_MS     2
#define POLL_TRIES  1000
// A transport that answered with DIAG_F_MORE permanently set would spin
// forever; DIAG_REPLY_MAX bounds a real reply anyway.
#define MAX_CHUNKS  (DIAG_REPLY_MAX / DIAG_CHUNK + 1)

// THROUGH sys_call(), which every program exports: rt's sys_diag() is
// linked into the program, so one built before it would fail to load
// this library (tools/checks/check_libc_imports.py).
static int diag(struct diag_msg *m) {
    return (int)sys_call(SYS_DIAG, (uint64_t)(uintptr_t)m, 0, 0);
}

int udiag_ask(const char *name, const char *line, char **reply) {
    *reply = 0;
    if (strlen(line) > DIAG_CMD_LEN - 1) return UDIAG_TOOLONG;

    // On the heap: a reply buffer and a message are past a ring-3 frame.
    struct diag_msg *m = calloc(1, sizeof *m);
    char *out = malloc(DIAG_REPLY_MAX + 1);
    if (!m || !out) { free(m); free(out); return UDIAG_NOMEM; }
    size_t len = 0;
    int rc = UDIAG_OK;

    m->type = DIAG_CMD;
    strncpy(m->name, name, DIAG_NAME_LEN - 1);
    strncpy(m->text, line, DIAG_CMD_LEN - 1);
    int r = diag(m);
    if (r == -EBUSY) { rc = UDIAG_BUSY; goto done; }
    if (r <= 0)      { rc = UDIAG_NONE; goto done; }

    for (int tries = 0; m->flags & DIAG_F_PENDING; tries++) {
        if (tries >= POLL_TRIES) { rc = UDIAG_TIMEOUT; goto done; }
        usleep(POLL_MS * 1000);
        memset(m, 0, sizeof *m);
        m->type = DIAG_MORE;
        if (diag(m) <= 0) { rc = UDIAG_GONE; goto done; }
    }
    if (m->flags & DIAG_F_UNKNOWN) { rc = UDIAG_UNKNOWN; goto done; }

    for (int chunk = 0; ; chunk++) {
        size_t n = m->len;
        if (n > DIAG_REPLY_MAX - len) n = DIAG_REPLY_MAX - len;
        memcpy(out + len, m->text, n);
        len += n;
        if (!(m->flags & DIAG_F_MORE) || chunk + 1 >= MAX_CHUNKS) break;
        memset(m, 0, sizeof *m);
        m->type = DIAG_MORE;
        if (diag(m) <= 0) break;
    }

done:
    free(m);
    if (rc != UDIAG_OK) { free(out); return rc; }
    out[len] = '\0';
    *reply = out;
    return UDIAG_OK;
}

int udiag_serve(const char *name, int (*answer)(const struct diag_msg *ask, char *out, int cap)) {
    static int claimed;
    static char *reply;
    struct diag_msg m;
    if (!claimed) {
        memset(&m, 0, sizeof m);
        m.type = DIAG_CLAIM;
        strlcpy(m.name, name, sizeof m.name);
        claimed = diag(&m) == 1;
        if (!claimed) return 0;
    }
    memset(&m, 0, sizeof m);
    m.type = DIAG_TAKE;
    if (diag(&m) != 1) return 0;   // the common case, and the whole cost
    if (!reply) reply = malloc(DIAG_REPLY_MAX);
    int n = reply ? answer(&m, reply, DIAG_REPLY_MAX) : 0, sent = 0;
    do {   // DIAG_F_MORE on every piece but the last, which releases the asker
        int piece = n - sent > DIAG_CHUNK ? DIAG_CHUNK : n - sent;
        memset(&m, 0, sizeof m);
        m.type = DIAG_REPLY;
        if (n < 0) m.flags = DIAG_F_UNKNOWN;   // not the same as an empty answer
        if (piece > 0) {
            memcpy(m.text, reply + sent, (size_t)piece);
            m.len = (uint32_t)piece;
            sent += piece;
        }
        if (sent < n) m.flags = DIAG_F_MORE;
        diag(&m);
    } while (sent < n);
    return 1;
}
