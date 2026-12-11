// init: the service descriptors in /etc/services.d, read into g_svc[] and
// put in start order. The design is init.c's header.
#include "init_internal.h"
#include <stddef.h>  // offsetof

// A DESCRIPTOR ADDED AFTER BOOT WAITS THIS LONG BEFORE ITS FIRST START,
// and each later arrival restarts the wait for every one still waiting,
// so a set copied in one file after another starts as a set. Started on
// the first file alone, a service runs before an After=/Before= partner
// is even loaded -- an order init cannot take back. Removals and edits
// are NOT delayed (rm-then-kill must not restart the service), and
// any `service` request (`reload` among them) ends the wait, as an
// explicit daemon-reload is the only thing that loads a unit in systemd.
#define SETTLE_MS 1000
static int g_booted;   // the boot's own scan is done; later ones settle
static int g_arrived;  // a scan added a fresh descriptor

// Every service init has read, GROWN ON DEMAND (base/ugrow.h) as
// descriptors appear -- it held 16, then 64, and each cap silently lost
// the services past it. A row's index is its identity for the order and
// the edges below, so rows are only ever appended. THE ARRAY MAY MOVE
// in load_service(): nothing keeps a `struct service *` across a scan.
struct service *g_svc;

int g_svc_count;
static int g_svc_cap;
struct etc_config_buf g_cfg;
// What an absent (or unallocatable) string field holds: "" that is never freed.
static char g_none[1];

// A descriptor key into `*field`, at its length; g_none when absent.
static void svc_str(char **field, const char *key) {
    char *v = uconf_buf_dup(&g_cfg, 0, key);
    if (*field && *field != g_none) free(*field);
    *field = v ? v : g_none;
}
static unsigned long long g_fs_gen;

// --- service descriptors ---------------------------------------------

// A descriptor is read WHOLE, at its own size (base/uconf.c); g_cfg is
// reused from one descriptor to the next, so the last one is freed
// before each read. The one refusal left is a file over the sanity
// bound, and it is SAID with both figures: the next line a reader sees
// is "has no Exec=", which would otherwise present a size problem as a
// broken service.
int read_file(const char *path, struct etc_config_buf *buf) {
    etc_config_buf_free(buf);
    if (uconf_load(path, buf)) return 1;
    struct sys_stat st;
    if (sys_stat(path, &st) == 0 && st.size > ETC_CONFIG_FILE_MAX)
        logf2("init: %s is %u bytes, over the %u a config file may be -- not read\n",
              path, (unsigned)st.size, (unsigned)ETC_CONFIG_FILE_MAX);
    return 0;
}

// CPUSchedulingPolicy=/CPUSchedulingPriority= from g_cfg, for a service
// descriptor and an /etc/realtime.d entry alike: *policy is SCHED_*, or
// -1 when absent or bad (said, naming `who`), and *prio 1..99 under RT.
void parse_sched_keys(const char *who, int *policy, int *prio) {
    char sp[16];
    *policy = -1;
    *prio = 0;
    if (etc_config_buf_get(&g_cfg, "CPUSchedulingPolicy", sp, sizeof sp)) {
        if (k_strcmp(sp, "fifo") == 0)       *policy = SCHED_FIFO;
        else if (k_strcmp(sp, "rr") == 0)    *policy = SCHED_RR;
        else if (k_strcmp(sp, "other") == 0) *policy = SCHED_OTHER;
        else logf1("init: %s has an unknown CPUSchedulingPolicy=, ignoring it\n", who);
    }
    if (*policy == SCHED_FIFO || *policy == SCHED_RR) {
        char *end = 0;
        *prio = etc_config_buf_get(&g_cfg, "CPUSchedulingPriority", sp, sizeof sp)
                ? (int)strtol(sp, &end, 10) : 0;
        if (!end || *end || *prio < SCHED_RT_PRIO_MIN || *prio > SCHED_RT_PRIO_MAX) {
            logf1("init: %s needs a CPUSchedulingPriority= of 1..99, ignoring its policy\n", who);
            *policy = -1;
            *prio = 0;
        }
    }
}

// --- the descriptor's keys, as a table ----------------------------------
//
// systemd's load-fragment table, toy-sized: a key, what kind of value it
// takes and the field it lands in. EVERY KEY IS RESET ON EVERY READ --
// absent is the default, not "leave it" -- so deleting a key from a
// descriptor and letting init rescan actually drops it. AN UNKNOWN WORD
// KEEPS THE DEFAULT AND IS SAID, like every other /etc reader here: a
// typo that silently changed a restart policy would be found the day the
// service dies and stays dead.
enum svc_key_kind {
    KEY_STR,      // a heap string at its own length; g_none when absent
    KEY_WORD,     // one of `words`, into an int; `def` when absent or unknown
    KEY_MS,       // a positive count of ms; `def` when absent or not positive
};

struct svc_word { const char *word; int value; };

struct svc_key {
    const char *key;
    enum svc_key_kind kind;
    size_t off;                        // the field in struct service
    long long def;
    const struct svc_word *words;      // KEY_WORD, ending { 0 }
    const char *fallback;              // KEY_WORD: what an unknown word is said to mean
};

static const struct svc_word TTY_WORDS[]     = { { "vt", 1 }, { 0 } };
static const struct svc_word SEAT_WORDS[]    = { { "yes", 1 }, { "no", 0 }, { 0 } };
static const struct svc_word SESSION_WORDS[] = { { "none", 1 }, { 0 } };
static const struct svc_word RESTART_WORDS[] = {
    { "no", SVC_RESTART_NO }, { "on-failure", SVC_RESTART_ON_FAILURE },
    { "always", SVC_RESTART_ALWAYS }, { 0 } };
static const struct svc_word STDOUT_WORDS[]  = { { "log", 1 }, { "inherit", 0 }, { 0 } };
static const struct svc_word STDERR_WORDS[]  = { { "kmsg", 0 }, { "inherit", 1 }, { 0 } };
static const struct svc_word READY_WORDS[]   = {
    { "spawn", SVC_READY_SPAWN }, { "notify", SVC_READY_NOTIFY }, { 0 } };

#define SVC_FIELD(f) offsetof(struct service, f)

// Exec=, User=, After=/Before=, the CPU keys and Nice= are read by hand in
// load_service(): each has a rule of its own a row cannot say.
static const struct svc_key SVC_KEYS[] = {
    // A TEMPLATE (systemd's getty@/autovt@): one instance per text VT,
    // never started itself -- init_session.c.
    { "TTY",            KEY_WORD, SVC_FIELD(tty_vt),     0, TTY_WORDS,  "ignoring it" },
    // Absent is an empty argument string: no arguments is the common case.
    { "Args",           KEY_STR,  SVC_FIELD(args), 0, 0, 0 },
    { "Seat",           KEY_WORD, SVC_FIELD(seat),       0, SEAT_WORDS, "using no" },
    { "Session",        KEY_WORD, SVC_FIELD(no_session), 0, SESSION_WORDS, "ignoring it" },
    { "NoSessionExec",  KEY_STR,  SVC_FIELD(nosess_exec), 0, 0, 0 },
    { "NoSessionArgs",  KEY_STR,  SVC_FIELD(nosess_args), 0, 0, 0 },
    { "NoSessionUser",  KEY_STR,  SVC_FIELD(nosess_user), 0, 0, 0 },
    { "Restart",        KEY_WORD, SVC_FIELD(restart), SVC_RESTART_ON_FAILURE, RESTART_WORDS,
      "using on-failure" },
    // systemd's StandardOutput=: a service's output belongs in the log,
    // tagged with its name, not on a console nobody watches once the
    // compositor owns the screen. `inherit` is for one that writes to the
    // terminal it was started from.
    { "StandardOutput", KEY_WORD, SVC_FIELD(stdout_log), 1, STDOUT_WORDS, "using log" },
    // `kmsg` puts fd 2 on the kernel log; `inherit` is systemd's meaning --
    // the SAME place as stdout -- so the console shell's errors reach it.
    { "StandardError",  KEY_WORD, SVC_FIELD(stderr_as_stdout), 0, STDERR_WORDS, "using kmsg" },
    { "Ready",          KEY_WORD, SVC_FIELD(ready_mode), SVC_READY_SPAWN, READY_WORDS,
      "using spawn" },
    // ZERO OR NEGATIVE IS REFUSED, not honoured: a ReadyTimeout= barrier
    // that expires before the service can answer, a StopTimeout= that is
    // SIGKILL at once. There is no way to spell "wait forever" on purpose
    // -- see init.c's header on why no key may leave the machine with
    // nothing started, or make a shutdown wait without end.
    { "ReadyTimeout",   KEY_MS,   SVC_FIELD(ready_timeout_ms), SVC_READY_TIMEOUT_MS, 0, 0 },
    { "StopTimeout",    KEY_MS,   SVC_FIELD(stop_timeout_ms),  SVC_STOP_TIMEOUT_MS, 0, 0 },
};

// Rights= and Sandbox=, word lists. AN UNKNOWN WORD STARTS NOTHING: a
// typo in Sandbox= would give up nothing, and one in Rights= would start a
// service that fails at its first privileged call -- either way the log
// line is the only clue, so it is said here, where the word is.
static void read_rights_and_sandbox(struct service *s) {
    static const char *const RIGHTS[] = CRED_RIGHT_WORDS;
    s->rights = s->promises = 0;
    s->sandboxed = s->bad_words = 0;
    char *v = uconf_buf_dup(&g_cfg, 0, "Rights");
    for (char *w = v ? strtok(v, " \t") : 0; w; w = strtok(0, " \t")) {
        unsigned i = 0;
        while (i < sizeof RIGHTS / sizeof RIGHTS[0] && strcmp(RIGHTS[i], w)) i++;
        if (i == sizeof RIGHTS / sizeof RIGHTS[0]) {
            snprintf(g_msg, sizeof g_msg, "init: %s has an unknown right '%s' in Rights= -- not starting it\n",
                     s->name, w);
            sys_eprint(g_msg);
            s->bad_words = 1;
        } else {
            s->rights |= CRED_RIGHT_FIRST << i;
        }
    }
    if (s->rights && !s->user[0])
        logf1("init: %s has Rights= but no User= -- root holds them all already\n", s->name);
    free(v);
    v = uconf_buf_dup(&g_cfg, 0, "Sandbox");
    if (v) {
        long bits = pledge_bits(v);
        if (bits < 0) {
            logf1("init: %s has an unknown promise in Sandbox= -- not starting it\n", s->name);
            s->bad_words = 1;
        } else {
            s->promises = (unsigned)bits;
            s->sandboxed = 1;
        }
        free(v);
    }
}

static void read_key(struct service *s, const struct svc_key *k) {
    void *field = (char *)s + k->off;
    if (k->kind == KEY_STR) {
        svc_str((char **)field, k->key);
        return;
    }
    char *v = uconf_buf_dup(&g_cfg, 0, k->key);
    if (k->kind == KEY_WORD) {
        int *out = field;
        *out = (int)k->def;
        if (v) {
            const struct svc_word *w = k->words;
            while (w->word && k_strcmp(w->word, v) != 0) w++;
            if (w->word) *out = w->value;
            else {
                snprintf(g_msg, sizeof g_msg, "init: %s has an unknown %s=, %s\n",
                         s->name, k->key, k->fallback);
                sys_eprint(g_msg);
            }
        }
    } else {
        unsigned long long *out = field;
        *out = (unsigned long long)k->def;
        int ms = v ? atoi(v) : 0;
        if (ms > 0) *out = (unsigned long long)ms;
        else if (v) {
            snprintf(g_msg, sizeof g_msg, "init: %s has a non-positive %s=, using the default\n",
                     s->name, k->key);
            sys_eprint(g_msg);
        }
    }
    free(v);
}

static void load_service(const char *file) {
    char *path = 0;
    if (asprintf(&path, SERVICES_DIR "/%s", file) < 0) path = 0;
    int read = path && read_file(path, &g_cfg);
    if (!read) logf1("init: could not read %s\n", path ? path : file);
    free(path);
    if (!read) return;

    char want[SVC_NAME_MAX];
    // No Target= means EVERY target. That is the useful default: a
    // service with no opinion should run on a text boot as well as a
    // graphical one, and requiring the key would make the common case
    // the verbose one.
    if (etc_config_buf_get(&g_cfg, "Target", want, sizeof want)
        && k_strcmp(want, g_target) != 0)
        return;

    char name[SVC_NAME_MAX];
    if (!etc_config_buf_get(&g_cfg, "Name", name, sizeof name))
        k_strlcpy(name, file, sizeof name);

    // A RESCAN UPDATES IN PLACE. Matching on Name means a service keeps
    // its pid, its failure count and its backoff across a reload -- a
    // fresh entry would look "not running" and be started a second time,
    // which is how a live-reload feature turns into a fork bomb.
    struct service *s = find_service(name);

    if (!s) {
        if (!UGROW(g_svc, g_svc_cap, g_svc_count + 1)) {
            logf1("init: out of memory, ignoring %s\n", file);
            return;
        }
        s = &g_svc[g_svc_count++];
        k_memset(s, 0, sizeof *s);
        k_strlcpy(s->name, name, sizeof s->name);
        s->exec = s->args = s->nosess_exec = s->nosess_args = s->nosess_user = g_none;
        if (g_booted) s->fresh = g_arrived = 1;
    }
    s->seen = 1;
    s->disabled = 0;

    // Exec is the one key with no sensible default: a service with no
    // command is not a service. Refused loudly -- a descriptor that
    // silently does nothing is indistinguishable from one that is not
    // being read at all.
    //
    // AN EMPTY exec IS THE "cannot be started" STATE, and returning
    // without setting it is what made the refusal a lie: the entry is
    // already in g_svc[] by this point, so start_due() spawned the
    // empty path five times over while the log claimed it was ignored.
    // It is deliberately NOT the `disabled` flag, which is sticky
    // across rescans -- a descriptor that gains an Exec= later is
    // re-read here and starts, with no separate un-disable step.
    svc_str(&s->exec, "Exec");
    if (!s->exec[0]) {
        logf1("init: %s has no Exec=, will not start it\n", file);
        return;
    }

    for (size_t i = 0; i < sizeof SVC_KEYS / sizeof SVC_KEYS[0]; i++)
        read_key(s, &SVC_KEYS[i]);

    if (!etc_config_buf_get(&g_cfg, "User", s->user, sizeof s->user))
        s->user[0] = '\0';
    s->user_bad = strlen(s->user) >= sizeof s->user - 1;
    if (s->user_bad) logf1("init: %s has a User= too long to be an account -- not starting it\n", s->name);
    s->user_session = !s->user_bad && strcmp(s->user, "@session") == 0;
    read_rights_and_sandbox(s);

    // Absent means unconstrained; cleared rather than left alone, like the
    // table's keys.
    if (!etc_config_buf_get(&g_cfg, "After", s->after, sizeof s->after))
        s->after[0] = '\0';
    if (!etc_config_buf_get(&g_cfg, "Before", s->before, sizeof s->before))
        s->before[0] = '\0';
    if (k_strlen(s->after) == sizeof s->after - 1 || k_strlen(s->before) == sizeof s->before - 1) {
        snprintf(g_msg, sizeof g_msg, "init: %s: an After=/Before= list is %u bytes or more -- cut\n",
                 s->name, (unsigned)(sizeof s->after - 1));
        sys_eprint(g_msg);
    }

    // systemd's three CPU keys. A bad value is said and ignored, like every
    // key here: the service then simply runs as an ordinary process.
    char sp[16];
    parse_sched_keys(s->name, &s->sched_policy, &s->sched_prio);
    s->has_nice = 0;
    if (etc_config_buf_get(&g_cfg, "Nice", sp, sizeof sp)) {
        char *end = 0;
        s->nice = (int)strtol(sp, &end, 10);
        if (*end || s->nice < -20 || s->nice > 19)
            logf1("init: %s has a Nice= outside -20..19, ignoring it\n", s->name);
        else
            s->has_nice = 1;
    }
}
// --- start order -----------------------------------------------------
//
// A topological sort over the After=/Before= edges, recomputed after
// every scan and read by start_due(). Three properties, each a choice
// rather than a consequence:
//
//   IT IS STABLE. Ties are broken by a service's index in g_svc[], i.e.
//   the order its descriptor was read, so services with no ordering
//   constraints between them keep exactly the behaviour they had before
//   this existed. An unstable sort would let an unrelated edit reshuffle
//   unrelated services, which is the failure mode that makes an
//   ordering feature untrustworthy.
//
//   BOTH KEYS PRODUCE THE SAME EDGE. `After=B` on A and `Before=A` on B
//   are the same constraint written from either end, exactly as in
//   systemd -- which matters because the two ends are usually owned by
//   different people: a service can order itself against one it must not
//   have to edit.
//
//   A MALFORMED GRAPH NEVER FAILS A BOOT. A cycle logs a line and has
//   one edge dropped; a name that matches no loaded service logs a line
//   and is ignored. systemd does the former; the reason to do it here is
//   harsher than tidiness -- a machine that starts nothing has no
//   console left to fix itself from, so a typo in an ordering key must
//   never be able to reach that state.

// Both sized to the services at the last build_order(). g_edge is an
// n x n matrix flattened at stride `g_edge_n`, read through edge().
int *g_order;
static unsigned char *g_edge;   // edge(a, b): a spawns before b
static int g_order_cap, g_edge_cap, g_edge_n;

unsigned char *edge(int a, int b) {
    static unsigned char none;
    if (a < 0 || b < 0 || a >= g_edge_n || b >= g_edge_n) { none = 0; return &none; }
    return &g_edge[a * g_edge_n + b];
}

// The loaded service called `tok` (a token of `len` bytes, not
// NUL-terminated), or -1.
static int find_service_n(const char *tok, int len) {
    for (int i = 0; i < g_svc_count; i++) {
        if (k_strncmp(g_svc[i].name, tok, (size_t)len) == 0
            && g_svc[i].name[len] == '\0')
            return i;
    }
    return -1;
}

// Walks a space-separated name list and records one edge per name.
// `self_first` is what the key means: Before= puts self first, After=
// puts the named service first.
static void add_edges(int self, const char *list, int self_first,
                      const char *key) {
    const char *p = list;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        const char *start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != ',') p++;
        int len = (int)(p - start);
        if (len <= 0) continue;

        int other = find_service_n(start, len);
        if (other < 0) {
            // Not necessarily a typo: a service on the OTHER boot target
            // was never loaded, and naming it is a perfectly reasonable
            // thing for a descriptor to do. init cannot tell the two
            // apart, so it says what it saw rather than guessing which.
            char nm[SVC_NAME_MAX];
            int n = len < (int)sizeof nm - 1 ? len : (int)sizeof nm - 1;
            k_memcpy(nm, start, (size_t)n);
            nm[n] = '\0';
            snprintf(g_msg, sizeof g_msg,
                     "init: %s: %s=%s names no loaded service, ignoring it\n",
                     g_svc[self].name, key, nm);
            sys_eprint(g_msg);
            continue;
        }
        if (other == self) continue; // ordering against yourself is a no-op

        if (self_first) *edge(self, other) = 1;
        else            *edge(other, self) = 1;
    }
}

// Recomputes g_order[]. Called once per scan, never per pass -- the
// graph can only change when a descriptor does.
static void build_order(void) {
    static unsigned char *done;
    static int done_cap;
    int n = g_svc_count;
    if (!UGROW(g_order, g_order_cap, n) || !UGROW(g_edge, g_edge_cap, n * n) ||
        !UGROW(done, done_cap, n)) {
        // The OLD order stays, for the services it covers; a service
        // read since is not started until memory allows a rebuild.
        logf1("init: out of memory ordering services%s\n", "");
        return;
    }
    g_edge_n = n;
    k_memset(g_edge, 0, (size_t)n * (size_t)n);
    for (int i = 0; i < g_svc_count; i++) {
        if (g_svc[i].after[0])  add_edges(i, g_svc[i].after, 0, "After");
        if (g_svc[i].before[0]) add_edges(i, g_svc[i].before, 1, "Before");
    }

    // Kahn's algorithm, scanning from the front each round so the first
    // eligible service always wins -- that is what makes it stable.
    k_memset(done, 0, (size_t)n);

    for (int out = 0; out < g_svc_count; out++) {
        int pick = -1;
        for (int i = 0; i < g_svc_count && pick < 0; i++) {
            if (done[i]) continue;
            int blocked = 0;
            for (int j = 0; j < g_svc_count; j++)
                if (!done[j] && *edge(j, i)) { blocked = 1; break; }
            if (!blocked) pick = i;
        }

        if (pick < 0) {
            // Everything left is inside a cycle. Take the lowest index,
            // which drops its incoming edges -- systemd's "breaking
            // ordering cycle by deleting job". Named loudly: an ordering
            // that is silently not honoured is worse than none, because
            // the descriptor still says it was asked for.
            for (int i = 0; i < g_svc_count; i++)
                if (!done[i]) { pick = i; break; }
            logf1("init: ordering cycle -- starting %s anyway\n",
                  g_svc[pick].name);
            // AND THE EDGES ARE REALLY DROPPED, not merely stepped over.
            // The sort alone could leave them in g_edge because it
            // only ever reads them once; the readiness barrier reads
            // them EVERY pass, so a surviving cycle edge would be a
            // wait for something that is itself waiting -- the exact
            // "machine with nothing started" this init refuses to be
            // able to reach.
            for (int j = 0; j < g_svc_count; j++) *edge(j, pick) = 0;
        }

        done[pick] = 1;
        g_order[out] = pick;
    }
}

// Sets when every fresh, never-started service may first start -- one
// moment for all of them, so start_due() starts them in g_order.
void hold_fresh(unsigned long long due) {
    for (int i = 0; i < g_svc_count; i++)
        if (g_svc[i].fresh && !g_svc[i].started_once) g_svc[i].due_ms = due;
}

// Scans /etc/services.d and reconciles it against what is running.
// `announce` keeps the boot message off every subsequent rescan.
void load_services(int announce) {
    for (int i = 0; i < g_svc_count; i++) g_svc[i].seen = 0;

    // **RESCUE STARTS NOTHING, and that is the whole of what it is.**
    // No desktop, no console shell, no daemons -- so the KERNEL's own
    // shell owns the console, which is the shell that still works when
    // the filesystem is too broken for /bin/tosh to load and the one
    // carrying the kernel introspection commands ring 3 has no
    // equivalent for. systemd's rescue.target.
    //
    // Enforced HERE rather than by a Target= on every descriptor,
    // because "no Target= means every target" is the useful default for
    // an ordinary service and would otherwise make rescue the one target
    // every one of them had to name.
    if (k_strcmp(g_target, TARGET_RESCUE) == 0) {
        if (announce)
            sys_eprint("init: target rescue -- starting no services; the "
                       "kernel shell owns the console\n");
        return;
    }

    // PAGED, at the directory's own size (base/ulistdir.h).
    struct ulist_entry *ents = NULL;
    int n = ulistdir(SERVICES_DIR, &ents);
    if (n <= 0) {
        // Not an error. A machine with no service files is a machine
        // that starts nothing, which is what a bare disk image gives
        // you -- and is recoverable, since the kernel's own shell only
        // stands down for a console service that exists.
        if (announce) sys_eprint("init: no services in " SERVICES_DIR "\n");
    }

    g_arrived = 0;
    for (int i = 0; i < n; i++) {
        if (ents[i].is_dir) continue;
        load_service(ents[i].name);
    }
    free(ents);
    g_booted = 1;
    if (g_arrived) hold_fresh(now_ms() + SETTLE_MS);

    // A DESCRIPTOR THAT HAS GONE AWAY DISABLES ITS SERVICE, and does not
    // stop it. That is systemd's `disable`, not `stop`, and the split is
    // deliberate: killing a running process because someone edited a
    // file in /etc is a surprise, while quietly refusing to restart it
    // is what "I no longer want this service" actually means. It is also
    // the only way to take a supervised service out of init's hands
    // without a reboot -- `delete /etc/services.d/toywm` then `kill` the
    // pid, which is exactly what a test needing the compositor role has
    // to do.
    for (int i = 0; i < g_svc_count; i++) {
        struct service *sv = &g_svc[i];
        if (sv->seen || sv->disabled) continue;
        sv->disabled = 1;
        logf1("init: %s -- descriptor gone, will not restart it\n", sv->name);
    }

    build_order();
}

// Has anything in SERVICES_DIR changed since the last look? One integer
// compare, no I/O. SCOPED TO THE DIRECTORY (SYS_FS_GENERATION_OF): the
// whole-filesystem counter moved for every log line logd wrote, and each
// move re-read every descriptor -- about forty file calls per wake, all
// taking the volume lock. It says something there changed, never what,
// so a move means rescan.
static unsigned long long services_gen(void) {
    long long g = sys_fs_generation_of(SERVICES_DIR);
    return g > 0 ? (unsigned long long)g : sys_fs_generation();   // a refusal: the old scope
}

int services_changed(void) {
    unsigned long long gen = services_gen();
    if (gen == g_fs_gen) return 0;
    g_fs_gen = gen;
    return 1;
}

// Finds a service by name, or NULL. Names are what a descriptor's
// `Name=` says, which is also what After=/Before= resolve against.
struct service *find_service(const char *name) {
    for (int i = 0; i < g_svc_count; i++)
        if (k_strcmp(g_svc[i].name, name) == 0) return &g_svc[i];
    return 0;
}
