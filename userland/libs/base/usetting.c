// See usetting.h.
#include "base/usetting.h"
#include "rt/ulock.h"
#include "base/usetting_schema.h"
#include "rt/sys.h"
#include "knum.h"
#include "base/uconf.h"
#include "base/usetting_text.h"
#include "base/usetting_decl.h"
#include "base/upriv.h"
#include "cred_abi.h"
#include "syscall_abi.h"   // SYS_GETCRED
#include <errno.h>
#include <unistd.h>   // geteuid
#include <stdlib.h>
#include "base/ugrow.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>   // strcasecmp

// --- the merged registry ---------------------------------------------

// The kernel's own count, and the generation that rides every reply.
// Asked before any index is split, which is what makes one syscall
// answer both questions.
static int kernel_count(uint32_t *generation) {
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_COUNT;
    if (sys_setting(&m) != 0) return -1;
    if (generation) *generation = m.generation;
    return (int)m.count;
}

// Announce a change this process made by writing /etc itself. The
// counter lives in the kernel because every consumer already polls it
// (see SETTING_OP_TOUCH in abi/setting_abi.h).
static void touch(uint32_t *generation) {
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_TOUCH;
    if (sys_setting(&m) == 0 && generation) *generation = m.generation;
}

static void fill_from_schema(const struct uschema *s, struct setting_msg *m) {
    strlcpy(m->name, s->name, sizeof m->name);
    strlcpy(m->ns, s->ns, sizeof m->ns);
    strlcpy(m->label, s->label, sizeof m->label);
    // The file a write goes to here: the person's for a user key, as
    // "~/.config/<file>" when the full path outgrows the ABI's field.
    if (uschema_target(s, m->file, sizeof m->file) < 0) {
        const char *base = strrchr(s->file, '/');
        snprintf(m->file, sizeof m->file, "~/.config/%s", base ? base + 1 : s->file);
    }
    strlcpy(m->category, s->category, sizeof m->category);
    strlcpy(m->group, s->group, sizeof m->group);
    m->type = s->type;
    m->count = uschema_choice_count(s);
    m->imin = m->imax = m->istep = 0;
    m->unit[0] = '\0';
    if (s->type == SETTING_ABI_TYPE_INT) {
        m->imin = s->min;
        m->imax = s->max;
        m->istep = s->step;
        strlcpy(m->unit, s->unit, sizeof m->unit);
    }
    // ONE READ, NOT TWO: `value` is what the file says or the default,
    // so asking uschema_get() after uschema_stored() would open and
    // parse the same document a second time -- 50 reads across a `config
    // list` rather than 25.
    m->stored[0] = '\0';
    uschema_stored(s, m->stored, sizeof m->stored);
    strlcpy(m->value, m->stored[0] ? m->stored : s->def, sizeof m->value);
    // A SCHEMA SETTING IS UNAVAILABLE ONLY THROUGH ANOTHER DECLARED ONE.
    // `unavailable` otherwise describes the MACHINE -- a control policy
    // or hardware has taken away -- a sentence only the owner of the knob
    // can write, and a way for /etc to invent one would let it disable a
    // control the kernel is perfectly willing to change. Requires= can
    // name only another DECLARED setting (uschema_unmet()), so it links
    // two knobs /etc already owns and reaches nothing of the kernel's.
    if (uschema_unmet(s, m->unavailable, sizeof m->unavailable) && s->otherwise[0])
        strlcpy(m->value, s->otherwise, sizeof m->value);
    m->sflags = s->scope == USCHEMA_SCOPE_USER ? SETTING_ABI_SF_PERSON
              : s->scope == USCHEMA_SCOPE_SEAT ? SETTING_ABI_SF_SEAT : 0;
    uschema_text(s, m);
}

// One choice in REGISTRY order: the kernel's or the schema's, with the
// display name filled from /usr/share/settings.
static int raw_choice(struct setting_msg *m, int kcount, uint32_t gen) {
    if (m->index < kcount) {
        int rc = sys_setting(m);
        if (rc != 0) return rc;
        uschema_choice_label_for(m->ns, m->name, m->value, m->label, sizeof m->label);
        return 0;
    }
    struct uschema s;
    if (!uschema_at(m->index - kcount, &s)) return -1;
    m->generation = gen;
    if (!uschema_choice(&s, m->choice, m->value, sizeof m->value)) return -1;
    uschema_choice_label(&s, m->value, m->label, sizeof m->label);
    return 0;
}

// --- `Sort=label`: the choice order every front end sees ---------------
//
// HERE, NOT IN A CLIENT, so System Settings, `config` and anything else
// enumerating SETTING_OP_CHOICE agree. Per setting INDEX and per
// generation, one entry that says whether the setting is sorted -- learned
// for free from SETTING_OP_INFO's parse of its text file, which every
// front end asks first, or with one read of `Sort=` if CHOICE comes
// first -- and, for a sorted one only, its choices (value and label)
// already in order. So an unsorted setting costs nothing beyond its
// ordinary CHOICE, and a sorted one is enumerated once and then answered
// with no I/O at all. A list can grow without the generation moving (a
// file dropped into /usr/share/kbs); the cache is per process, so a fresh
// process sees it.
#define CHOICE_RUNAWAY 4096   // a guard against a provider that never ends, not a size

struct choice_info {
    uint32_t gen;
    int known, sorted, built, count, cap;
    char ns[SETTING_ABI_NS_MAX], name[SETTING_ABI_NAME_MAX];
    char (*value)[SETTING_ABI_VALUE_MAX];
    char (*label)[SETTING_ABI_LABEL_MAX];
};
static struct choice_info *g_ci;
static int g_ci_cap;

static void ci_forget_choices(struct choice_info *e) {
    free(e->value);
    free(e->label);
    e->value = 0;
    e->label = 0;
    e->count = e->cap = 0;
}

// The entry for `index` at `gen`, reset if it describes another
// generation; 0 for an index no setting has, or out of memory (the
// caller answers unsorted). Checked against the registry BEFORE growing,
// so a caller's bogus index cannot size the table.
static struct choice_info *ci_for(int index, uint32_t gen, int kcount) {
    // A kernel index is in range without listing /usr/share/settings, which
    // reads every declaration; only a declared one needs the count.
    if (index < 0 || (index >= kcount && index >= kcount + uschema_count())) return 0;
    if (index >= g_ci_cap) {
        int cap = g_ci_cap ? g_ci_cap : 64;
        while (cap <= index) cap *= 2;   // bounded: index < the registry's size
        struct choice_info *n = realloc(g_ci, (size_t)cap * sizeof *n);
        if (!n) return 0;
        memset(n + g_ci_cap, 0, (size_t)(cap - g_ci_cap) * sizeof *n);
        g_ci = n;
        g_ci_cap = cap;
    }
    struct choice_info *e = &g_ci[index];
    if (e->gen != gen || !e->known) {
        free(e->value);
        free(e->label);
        memset(e, 0, sizeof *e);
        e->gen = gen;
    }
    return e;
}

static void ci_learn(int index, uint32_t gen, int kcount, const char *ns,
                     const char *name, int sorted) {
    struct choice_info *e = ci_for(index, gen, kcount);
    if (!e || e->known) return;
    e->known = 1;
    e->sorted = sorted;
    strlcpy(e->ns, ns, sizeof e->ns);
    strlcpy(e->name, name, sizeof e->name);
}

// Enumerate a sorted setting's choices once, in label order. On failure
// nothing is kept, so a retry starts from an empty list.
static int ci_build(struct choice_info *e, int index, int kcount, uint32_t gen) {
    ci_forget_choices(e);
    for (int c = 0; c < CHOICE_RUNAWAY; c++) {
        struct setting_msg t;
        memset(&t, 0, sizeof t);
        t.op = SETTING_OP_CHOICE;
        t.index = (uint32_t)index;
        t.choice = (uint32_t)c;
        if (raw_choice(&t, kcount, gen) != 0) break;
        if (e->count == e->cap) {
            int cap = e->cap ? e->cap * 2 : 32;
            void *v = realloc(e->value, (size_t)cap * sizeof *e->value);
            if (!v) { ci_forget_choices(e); return 0; }
            e->value = v;
            void *l = realloc(e->label, (size_t)cap * sizeof *e->label);
            if (!l) { ci_forget_choices(e); return 0; }
            e->label = l;
            e->cap = cap;
        }
        strlcpy(e->value[e->count], t.value, sizeof e->value[0]);
        strlcpy(e->label[e->count], t.label[0] ? t.label : t.value, sizeof e->label[0]);
        e->count++;
    }
    // Insertion sort by label, both columns; a few dozen rows at most.
    char tv[SETTING_ABI_VALUE_MAX], tl[SETTING_ABI_LABEL_MAX];
    for (int i = 1; i < e->count; i++)
        for (int j = i; j > 0 && strcasecmp(e->label[j - 1], e->label[j]) > 0; j--) {
            strlcpy(tv, e->value[j], sizeof tv);
            strlcpy(tl, e->label[j], sizeof tl);
            strlcpy(e->value[j], e->value[j - 1], sizeof tv);
            strlcpy(e->label[j], e->label[j - 1], sizeof tl);
            strlcpy(e->value[j - 1], tv, sizeof tv);
            strlcpy(e->label[j - 1], tl, sizeof tl);
        }
    e->built = 1;
    return 1;
}

static int sorted_choice(struct setting_msg *m, int kcount, uint32_t gen) {
    int index = (int)m->index;
    struct choice_info *e = ci_for(index, gen, kcount);
    if (e && e->known && !e->sorted) return raw_choice(m, kcount, gen);

    if (e && !e->known) {
        // CHOICE before INFO: learn the name, then read `Sort=` once.
        char ns[SETTING_ABI_NS_MAX] = "", name[SETTING_ABI_NAME_MAX] = "";
        int rc = -1;
        if (index < kcount) {
            rc = raw_choice(m, kcount, gen);
            strlcpy(ns, m->ns, sizeof ns);
            strlcpy(name, m->name, sizeof name);
        } else {
            struct uschema s;
            if (uschema_at(index - kcount, &s)) {
                strlcpy(ns, s.ns, sizeof ns);
                strlcpy(name, s.name, sizeof name);
            }
        }
        char word[8];
        int sorted = ns[0] && uschema_text_word(ns, name, SETTING_TEXT_KEY_SORT, word, sizeof word)
                     && !strcmp(word, "label");
        ci_learn(index, gen, kcount, ns, name, sorted);
        if (!sorted) return index < kcount ? rc : raw_choice(m, kcount, gen);
    }
    if (!e || !e->sorted) return raw_choice(m, kcount, gen);

    if (!e->built && !ci_build(e, index, kcount, gen)) return raw_choice(m, kcount, gen);
    if (m->choice < 0 || m->choice >= e->count) return -1;
    strlcpy(m->value, e->value[m->choice], sizeof m->value);
    strlcpy(m->label, e->label[m->choice], sizeof m->label);
    strlcpy(m->ns, e->ns, sizeof m->ns);
    strlcpy(m->name, e->name, sizeof m->name);
    m->generation = gen;
    return 0;
}

// Which half owns `name`, and the schema when it is this one.
#define OWNER_NONE   0
#define OWNER_KERNEL 1
#define OWNER_SCHEMA 2

// How many schema settings a BARE name matches. Answered from the
// cached listing, so it costs no I/O -- which is what makes it
// affordable on every GET and SET.
static int schema_bare_matches(const char *name, char *out_qualified,
                               uint32_t cap) {
    int n = 0;
    for (int i = 0; i < uschema_count(); i++) {
        struct uschema s;
        if (!uschema_at(i, &s)) continue;
        if (strcmp(s.name, name) != 0) continue;
        if (out_qualified && cap) snprintf(out_qualified, cap, "%s.%s", s.ns, s.name);
        n++;
    }
    return n;
}

// A BARE NAME MATCHING BOTH HALVES IS REFUSED, not resolved -- the rule
// api/setting.h sets for the kernel registry, kept across the split.
// Resolving by which half was asked first would make the answer depend
// on where a setting happens to live, which is exactly what a
// namespace exists to stop mattering.
// ---- the kernel's settings, for a thread that trusts its caches -----------
//
// A kernel setting's GET runs its getter, and its INFO reads the stored
// value from its file: either may wait under the volume's lock (the time
// zone's getter reads its file too). A thread that trusts the config cache
// (base/uconf.h) is answered from a SNAPSHOT of every kernel setting's INFO
// -- which carries the value -- taken on another thread by
// usetting_kernel_prefetch() whenever the settings may have moved, before
// the trusting thread hears of the change (toywm's config refresh). Until
// the first snapshot, it asks the kernel.
// `m` is the kernel's own INFO (what a name is matched against), `dec` the
// library's -- /usr/share/settings's text applied -- which info_at() answers.
struct kinfo { struct setting_msg m, dec; char q[SETTING_ABI_QUALIFIED_MAX]; int ok, dec_ok; };
static struct kinfo *g_ki;
static int g_nki = -1;           // -1: no snapshot yet; else the kernel's count then
static uint32_t g_ki_gen;
static volatile int g_ki_lock;

int usetting_kernel_prefetch(void) {
    uint32_t gen = 0;
    int n = kernel_count(&gen);
    if (n < 0) return -1;
    struct kinfo *v = calloc(n > 0 ? (size_t)n : 1, sizeof *v);
    if (!v) return -1;
    for (int i = 0; i < n; i++) {
        v[i].m.op = SETTING_OP_INFO;
        v[i].m.index = (uint32_t)i;
        v[i].ok = sys_setting(&v[i].m) == 0;
        if (v[i].ok) snprintf(v[i].q, sizeof v[i].q, "%s.%s", v[i].m.ns, v[i].m.name);
        v[i].dec.op = SETTING_OP_INFO;
        v[i].dec.index = (uint32_t)i;
        v[i].dec_ok = usetting_dispatch(&v[i].dec) == 0;   // this thread is not trusting: the real thing
    }
    ulock_take(&g_ki_lock);
    struct kinfo *old = g_ki;
    g_ki = v;
    g_nki = n;
    g_ki_gen = gen;
    ulock_drop(&g_ki_lock);
    free(old);
    return n;
}

// From the snapshot on a trusting thread: 1 with the INFO of the kernel's
// `index` (index >= 0) or of qualified `name` in *out -- the library's
// (`dec`) or the kernel's own -- 0 when the kernel has no such setting, -1
// when the kernel must be asked.
static int snapshot_info_of(int index, const char *name, int dec, struct setting_msg *out) {
    if (!uconf_trusted_here()) return -1;
    int r = -1;
    ulock_take(&g_ki_lock);
    if (g_nki >= 0) {
        r = 0;
        for (int i = 0; i < g_nki; i++) {
            if (!g_ki[i].ok || (dec && !g_ki[i].dec_ok)) continue;
            if (index >= 0 ? i != index : strcmp(g_ki[i].q, name) != 0) continue;
            *out = dec ? g_ki[i].dec : g_ki[i].m;
            out->generation = g_ki_gen;
            r = 1;
            break;
        }
    }
    ulock_drop(&g_ki_lock);
    return r;
}

static int snapshot_info(int index, const char *name, struct setting_msg *out) {
    return snapshot_info_of(index, name, 0, out);
}

// A kernel GET: 0 and the value in `m` when the kernel has `m->name`, as
// the syscall answers -- from the snapshot where it may be.
static int kernel_get(struct setting_msg *m) {
    struct setting_msg info;
    int r = strchr(m->name, '.') ? snapshot_info(-1, m->name, &info) : -1;
    if (r < 0) return sys_setting(m);
    if (!r) return -1;
    strlcpy(m->value, info.value, sizeof m->value);
    m->generation = info.generation;
    return 0;
}

static int resolve(const char *name, struct uschema *out, uint32_t *generation) {
    if (!name || !name[0]) return OWNER_NONE;

    struct setting_msg probe;
    memset(&probe, 0, sizeof probe);
    probe.op = SETTING_OP_GET;
    strlcpy(probe.name, name, sizeof probe.name);
    int in_kernel = kernel_get(&probe) == 0;
    if (in_kernel && generation) *generation = probe.generation;

    if (strchr(name, '.')) {
        if (in_kernel) return OWNER_KERNEL;
        return uschema_find(name, out) ? OWNER_SCHEMA : OWNER_NONE;
    }

    char qualified[SETTING_ABI_QUALIFIED_MAX];
    int matches = schema_bare_matches(name, qualified, sizeof qualified);
    if (in_kernel) return matches ? OWNER_NONE : OWNER_KERNEL; // ambiguous
    if (matches != 1) return OWNER_NONE;
    return uschema_find(qualified, out) ? OWNER_SCHEMA : OWNER_NONE;
}

// The caller holds the seat (CRED_SEAT). Through sys_call(): a runtime
// wrapper newer than the programs that load this library is not theirs.
static int at_seat(void) {
    static int seat = -1;   // a process's seat mark never changes
    if (seat < 0) {
        struct cred_info ci;
        seat = sys_call(SYS_GETCRED, (uint64_t)(uintptr_t)&ci, 0, 0) == 0 && (ci.flags & CRED_SEAT);
    }
    return seat;
}

// The kernel's priv_setting_check() for a DECLARED setting: the library
// writes its file itself, so the same rule is asked here (users D3b).
static int may_write(const struct uschema *s) {
    if (s->scope == USCHEMA_SCOPE_USER || geteuid() == 0) return 1;
    return s->scope == USCHEMA_SCOPE_SEAT && at_seat();
}

// A SEAT'S SETTING IS STORED AS THE MACHINE'S, in a file root owns (users
// D3b2a), so the person at the machine changes it through privd, which
// grants a request of seat settings alone without a prompt. `value` NULL
// is an UNSET. The result is the registry's, as a write here would answer.
static int seat_via_privd(const struct uschema *s) {
    return s->scope == USCHEMA_SCOPE_SEAT && geteuid() != 0;
}

static int seat_write(struct setting_msg *m, const char *value) {
    char v[SETTING_ABI_VALUE_MAX + 1];
    if (value) snprintf(v, sizeof v, "=%s", value);
    else snprintf(v, sizeof v, "-");
    const char *args[] = { m->name, v, 0 };
    int rc = upriv_action(UPRIV_ACT_SETTINGS, args, 0);
    if (rc < 0 && errno != EINVAL && errno != EIO) return -1;   // refused: errno says
    m->result = rc == 0 ? SETTING_SAVED : errno == EIO ? SETTING_UNSAVED : SETTING_INVALID;
    kernel_count(&m->generation);   // privd's write moved it
    return 0;
}

// --- a person's kernel settings (users D3c) ----------------------------
//
// A kernel setting marked a person's, written by a process WITH a person's
// layer (base/uconf.h: not root, XDG_CONFIG_HOME set), is APPLIED for the
// session and kept in the person's `~/.config/<file>` -- never /etc, whose
// value is the machine's and root's (SETTING_OP_APPLY, abi/setting_abi.h).

// 1 with `info` and `path` filled when `name` is one, 0 when it is not (or
// there is no person's layer), -1 when the person's file is out of reach.
static int person_kernel(const char *name, struct setting_msg *info, char *path, size_t cap) {
    // No person's layer at all (root, a service): no INFO walk for it.
    if (uconf_user_path("/etc/any.conf", path, (uint32_t)cap) == 0) return 0;
    if (usetting_info(name, info) != 0 || !(info->sflags & SETTING_ABI_SF_PERSON)) return 0;
    int rc = uconf_user_path(info->file, path, (uint32_t)cap);
    if (rc < 0) errno = ENAMETOOLONG;
    return rc;
}

// Off the stack: a path and two messages pass the 2 KiB frame budget.
struct person_scratch {
    struct setting_msg info, a;
    char path[UCONF_USER_PATH_MAX];
};

// The person's SET (`value`) or UNSET (NULL) of a kernel setting. 1 when
// `m` names no such setting -- the kernel answers it -- else the dispatch
// return, with `result` filled.
static int person_write(struct setting_msg *m, const char *value) {
    struct person_scratch *w = malloc(sizeof *w);
    if (!w) { errno = ENOMEM; return -1; }
    int rc = person_kernel(m->name, &w->info, w->path, sizeof w->path);
    if (rc <= 0) { free(w); return rc == 0 ? 1 : -1; }
    struct setting_msg *a = &w->a;
    memset(a, 0, sizeof *a);
    a->op = SETTING_OP_APPLY;
    strlcpy(a->name, m->name, sizeof a->name);
    if (value) strlcpy(a->value, value, sizeof a->value);
    if (sys_setting(a) != 0) { free(w); return -1; }   // EACCES: not at the seat
    m->generation = a->generation;
    if (a->result == SETTING_INVALID) {
        m->result = SETTING_INVALID;
    } else if (!value) {
        // As the kernel's UNSET answers: SAVED if the key was there.
        if (!uconf_get(w->path, w->info.name, a->value, sizeof a->value)) m->result = SETTING_INVALID;
        else m->result = uconf_unset(w->path, w->info.name) ? SETTING_SAVED : SETTING_UNSAVED;
    } else if (uconf_get(w->path, w->info.name, a->value, sizeof a->value) && !strcmp(a->value, value)) {
        m->result = SETTING_SAVED;   // already theirs: no write per slider step
    } else {
        uconf_user_dir_ensure();
        m->result = uconf_set(w->path, w->info.name, value) ? SETTING_SAVED : SETTING_UNSAVED;
    }
    free(w);
    return 0;
}

int usetting_dispatch(struct setting_msg *m) {
    if (!m) return -1;

    switch (m->op) {
    case SETTING_OP_COUNT: {
        uint32_t gen = 0;
        int kcount = kernel_count(&gen);
        if (kcount < 0) return -1;
        m->count = kcount + uschema_count();
        m->generation = gen;
        return 0;
    }

    case SETTING_OP_CHOICE: {
        uint32_t gen = 0;
        int kcount = kernel_count(&gen);
        if (kcount < 0) return -1;
        return sorted_choice(m, kcount, gen);
    }

    case SETTING_OP_INFO: {
        uint32_t gen = 0;
        int kcount = kernel_count(&gen);
        if (kcount < 0) return -1;
        if (m->index < kcount) {
            // A KERNEL SETTING'S PRESENTATION IS READ HERE TOO. Ring 0
            // answers what the setting IS -- its type, bounds, value --
            // and stopped reading /usr/share/settings at all, so the
            // description, the widget and a choice's display name are
            // filled from the same reader the declared settings use.
            // One parser for that directory instead of two.
            int rc = sys_setting(m);
            if (rc != 0) return rc;
            uschema_text_for(m->ns, m->name, m);
            ci_learn((int)m->index, gen, kcount, m->ns, m->name, !!(m->sflags & SETTING_ABI_SF_SORTED));
            return 0;
        }

        struct uschema s;
        if (!uschema_at(m->index - kcount, &s)) return -1;
        m->generation = gen;
        fill_from_schema(&s, m);
        ci_learn((int)m->index, gen, kcount, s.ns, s.name, !!(m->sflags & SETTING_ABI_SF_SORTED));
        return 0;
    }

    case SETTING_OP_GET: {
        struct uschema s;
        uint32_t gen = 0;
        switch (resolve(m->name, &s, &gen)) {
        case OWNER_KERNEL: return kernel_get(m);
        case OWNER_SCHEMA:
            uschema_effective(&s, m->value, sizeof m->value);
            kernel_count(&m->generation);
            return 0;
        default: return -1;
        }
    }

    case SETTING_OP_SET: {
        struct uschema s;
        uint32_t gen = 0;
        switch (resolve(m->name, &s, &gen)) {
        case OWNER_KERNEL: {
            int rc = person_write(m, m->value);
            return rc == 1 ? sys_setting(m) : rc;
        }
        case OWNER_SCHEMA: {
            if (!may_write(&s)) { errno = EACCES; return -1; }
            // ANNOUNCED ONLY IF SOMETHING CHANGED. A refused value
            // changed nothing, and so did setting a value to what it
            // already was -- and the kernel's setting_set() skips the
            // bump for exactly that second case, because everything
            // watching the generation does real work when it moves.
            int changed = 0;
            // UNAVAILABLE REFUSES A WRITE, as the ABI promises for a
            // kernel setting's. (An UNSET is allowed: the default is
            // always a safe place to go back to.)
            if (uschema_unmet(&s, 0, 0)) {
                m->result = SETTING_INVALID;
                kernel_count(&m->generation);
                return 0;
            }
            if (seat_via_privd(&s)) {
                // Checked here first: a refused value is the registry's
                // answer, not a refusal of the asker.
                if (!uschema_validate(&s, m->value)) {
                    m->result = SETTING_INVALID;
                    kernel_count(&m->generation);
                    return 0;
                }
                return seat_write(m, m->value);
            }
            m->result = (uint32_t)uschema_write(&s, m->value, &changed);
            if (changed) touch(&m->generation);
            else kernel_count(&m->generation);
            return 0;
        }
        default: return -1;
        }
    }

    case SETTING_OP_UNSET: {
        struct uschema s;
        uint32_t gen = 0;
        switch (resolve(m->name, &s, &gen)) {
        case OWNER_KERNEL: {
            int rc = person_write(m, NULL);
            return rc == 1 ? sys_setting(m) : rc;
        }
        case OWNER_SCHEMA:
            if (!may_write(&s)) { errno = EACCES; return -1; }
            if (seat_via_privd(&s)) return seat_write(m, NULL);
            m->result = (uint32_t)uschema_unset(&s);
            if (m->result != SETTING_INVALID) touch(&m->generation);
            else kernel_count(&m->generation);
            return 0;
        default: return -1;
        }
    }

    case SETTING_OP_RELOAD: {
        // A DECLARATION FILE MAY HAVE BEEN ADDED OR EDITED, and the
        // listing is cached, so the reload that re-reads /etc drops it.
        uschema_invalidate();
        int rc = sys_setting(m);
        if (rc != 0) return rc;
        // AND THE COUNT OF REJECTED VALUES COVERS BOTH HALVES. A
        // schema setting has no live copy to re-apply -- its owner
        // reads the file itself -- but `config reload`'s whole job is
        // to say that a hand edit was refused, and a reload that
        // reported only the kernel's settings would answer "Reloaded."
        // for a /etc/desktop.conf somebody had just typed a bad value
        // into. Validation is the only half there is here, so it is
        // the half that runs.
        for (int i = 0; i < uschema_count(); i++) {
            struct uschema s;
            char stored[SETTING_ABI_VALUE_MAX];
            if (!uschema_at(i, &s)) continue;
            if (!uschema_stored(&s, stored, sizeof stored) || !stored[0]) continue;
            if (!uschema_validate(&s, stored)) m->count++;
        }
        return 0;
    }

    // A PAGE'S OWN TEXT IS RING 3'S NOW, with the rest of the
    // presentation. The kernel refuses this op.
    case SETTING_OP_GROUP_TEXT: {
        char category[SETTING_ABI_CATEGORY_MAX];
        const char *slash = strchr(m->name, '/');
        if (!slash) return -1;
        uint32_t n = (uint32_t)(slash - m->name);
        if (n >= sizeof category) return -1;
        memcpy(category, m->name, n);
        category[n] = '\0';
        kernel_count(&m->generation);
        return uschema_group_text(category, slash + 1, m) ? 0 : -1;
    }

    // The config-FILE registry stays the kernel's: it indexes /etc
    // DOCUMENTS, which is a fact about the machine rather than
    // presentation, and a tunable's namespace is registered there.
    default:
        return sys_setting(m);
    }
}

// --- sidebar order ---------------------------------------------------

// Shared by both lookups below: an `Order=` from one section of
// pages.conf, or 0 when the section or the key is absent -- which is the
// same answer, because "no opinion" and "first" are both fine defaults
// for a list that then falls back to first-seen order.
static int order_of(const char *section) {
    char v[16];
    if (!usetting_decl_get1(USETTING_DECL_PAGES, section, SETTING_TEXT_KEY_ORDER, v, sizeof v) ||
        !v[0])
        return 0;
    char *end = 0;
    long n = strtol(v, &end, 10);
    if (end == v || (end && *end)) return 0;
    return (int)n;
}

int usetting_category_order(const char *category) {
    char path[192];
    if (!category || !category[0]) return 0;
    if (snprintf(path, sizeof path, "category.%s", category) <= 0)
        return 0;
    return order_of(path);
}

int usetting_group_order(const char *category, const char *group) {
    char path[192];
    if (!category || !category[0] || !group || !group[0]) return 0;
    if (snprintf(path, sizeof path, SETTING_TEXT_GROUP_PREFIX "%s.%s",
                 category, group) <= 0)
        return 0;
    return order_of(path);
}

int usetting_page_debug(const char *category, const char *group) {
    char path[192], v[8];
    if (!category || !category[0]) return 0;
    if (snprintf(path, sizeof path, "category.%s", category) > 0 &&
        usetting_decl_get1(USETTING_DECL_PAGES, path, SETTING_TEXT_KEY_DEBUG, v, sizeof v) &&
        !strcmp(v, "1"))
        return 1;
    if (!group || !group[0]) return 0;
    return snprintf(path, sizeof path, SETTING_TEXT_GROUP_PREFIX "%s.%s", category, group) > 0 &&
           usetting_decl_get1(USETTING_DECL_PAGES, path, SETTING_TEXT_KEY_DEBUG, v, sizeof v) &&
           !strcmp(v, "1");
}

// --- the by-name helpers ---------------------------------------------

int usetting_get(const char *name, char *out, size_t cap) {
    struct setting_msg m;
    if (cap) out[0] = '\0';
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_GET;
    strlcpy(m.name, name, sizeof m.name);
    if (usetting_dispatch(&m) != 0) return 0;
    strlcpy(out, m.value, cap);
    return 1;
}

int usetting_get_int(const char *name, int *out) {
    char v[SETTING_ABI_VALUE_MAX];
    uint32_t n;
    if (!usetting_get(name, v, sizeof v)) return 0;
    if (!k_parse_u32(v, &n) || n > 0x7fffffff) return 0;
    *out = (int)n;
    return 1;
}

void usetting_touch(void) { touch(0); }

int usetting_set(const char *name, const char *value) {
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_SET;
    strlcpy(m.name, name, sizeof m.name);
    strlcpy(m.value, value, sizeof m.value);
    if (usetting_dispatch(&m) != 0) return -1;
    return (int)m.result;
}

// The full INFO for merged index `i` into `out`; 0 or -1.
static int info_at(int i, struct setting_msg *out) {
    memset(out, 0, sizeof *out);
    if (snapshot_info_of(i, 0, 1, out) > 0) return 0;   // a kernel index, from memory
    out->op = SETTING_OP_INFO;
    out->index = (uint32_t)i;
    return usetting_dispatch(out);
}

// The kernel's index for `name`, filling `out` with its INFO; -1 when
// the kernel has no such setting. THE KERNEL'S FIRST, as the merged
// order puts it: a GET says whether it has the name at all, and only
// then are its own settings walked -- raw INFO, no declaration text
// read per entry.
static int kernel_find(const char *name, int kcount, struct setting_msg *out) {
    struct setting_msg m;
    memset(&m, 0, sizeof m);
    m.op = SETTING_OP_GET;
    strlcpy(m.name, name, sizeof m.name);
    if (kernel_get(&m) != 0) return -1;
    for (int i = 0; i < kcount; i++) {
        memset(&m, 0, sizeof m);
        if (snapshot_info(i, 0, &m) <= 0) {
            m.op = SETTING_OP_INFO;
            m.index = (uint32_t)i;
            if (sys_setting(&m) != 0) continue;
        }
        // Qualified, because a bare name is only unique until something
        // else registers one.
        char qualified[SETTING_ABI_QUALIFIED_MAX];
        snprintf(qualified, sizeof qualified, "%s.%s", m.ns, m.name);
        if (strcmp(qualified, name) != 0) continue;
        return info_at(i, out) == 0 ? i : -1;
    }
    return -1;
}

int usetting_find(const char *name, struct setting_msg *out) {
    memset(out, 0, sizeof *out);
    uint32_t gen = 0;
    int kcount = kernel_count(&gen);
    if (kcount < 0) return -1;
    int i = kernel_find(name, kcount, out);
    if (i >= 0) return i;
    int si = uschema_index_of(name);
    if (si >= 0 && info_at(kcount + si, out) == 0) return kcount + si;
    memset(out, 0, sizeof *out);
    return -1;
}

int usetting_each_name(int (*each)(int index, const char *ns, const char *name, void *ctx),
                       void *ctx) {
    uint32_t gen = 0;
    int kcount = kernel_count(&gen);
    if (kcount < 0) return -1;
    struct setting_msg m;
    for (int i = 0; i < kcount; i++) {
        memset(&m, 0, sizeof m);
        m.op = SETTING_OP_INFO;
        m.index = (uint32_t)i;
        if (sys_setting(&m) != 0) continue;
        if (each(i, m.ns, m.name, ctx)) return 0;
    }
    for (int i = 0; i < uschema_count(); i++) {
        const char *q = uschema_name_at(i);
        const char *dot = q ? strchr(q, '.') : 0;
        if (!dot || !dot[1]) continue;
        char ns[SETTING_ABI_NS_MAX];
        size_t len = (size_t)(dot - q);
        if (len >= sizeof ns) continue;
        memcpy(ns, q, len);
        ns[len] = 0;
        if (each(kcount + i, ns, dot + 1, ctx)) return 0;
    }
    return 0;
}

static int under_branch(const char *q, const char *branch, size_t len) {
    return !strncmp(q, branch, len) && q[len] == '.';
}

struct under { const char *branch; size_t len; };

// Any section, declaring or describing: text for a setting the kernel has
// not registered still names a branch.
static int section_under(const char *stem, const char *section,
                         const struct usetting_decl *d, void *ctx) {
    (void)d;
    const struct under *u = ctx;
    if (!strcmp(stem, USETTING_DECL_PAGES)) return 0;
    char q[SETTING_ABI_QUALIFIED_MAX];
    snprintf(q, sizeof q, "%s.%s", stem, section);
    return under_branch(q, u->branch, u->len);
}

int usetting_has_under(const char *branch) {
    size_t len = strlen(branch);
    uint32_t gen = 0;
    int kcount = kernel_count(&gen);
    struct setting_msg m;
    for (int i = 0; i < kcount; i++) {
        memset(&m, 0, sizeof m);
        m.op = SETTING_OP_INFO;
        m.index = (uint32_t)i;
        if (sys_setting(&m) != 0) continue;
        char q[SETTING_ABI_QUALIFIED_MAX];
        snprintf(q, sizeof q, "%s.%s", m.ns, m.name);
        if (under_branch(q, branch, len)) return 1;
    }
    struct under u = { branch, len };
    return usetting_decl_each(section_under, &u);
}

int usetting_info(const char *name, struct setting_msg *out) {
    memset(out, 0, sizeof *out);
    uint32_t gen = 0;
    int kcount = kernel_count(&gen);
    if (kcount < 0) return -1;
    if (kernel_find(name, kcount, out) >= 0) return 0;
    struct uschema s;
    if (!uschema_find(name, &s)) { memset(out, 0, sizeof *out); return -1; }
    memset(out, 0, sizeof *out);
    out->op = SETTING_OP_INFO;
    out->generation = gen;
    fill_from_schema(&s, out);
    return 0;
}

int usetting_set_int(const char *name, int value) {
    char v[16];
    snprintf(v, sizeof v, "%d", value);
    return usetting_set(name, v);
}

int usetting_choices(const char *name, char (**value)[SETTING_ABI_VALUE_MAX],
                     char (**label)[SETTING_ABI_LABEL_MAX], int *current) {
    struct setting_msg m;
    int index = usetting_find(name, &m);
    *current = -1;
    *value = 0;
    *label = 0;
    if (index < 0) return -1;
    char now[SETTING_ABI_VALUE_MAX] = "";
    usetting_get(name, now, sizeof now);
    char (*v)[SETTING_ABI_VALUE_MAX] = 0;
    char (*l)[SETTING_ABI_LABEL_MAX] = 0;
    int n = 0, vcap = 0, lcap = 0;
    for (;; n++) {
        memset(&m, 0, sizeof m);
        m.op = SETTING_OP_CHOICE;
        m.index = (uint32_t)index;
        m.choice = (uint32_t)n;
        if (usetting_dispatch(&m) != 0) break;
        if (!UGROW(v, vcap, n + 1) || !UGROW(l, lcap, n + 1)) {
            free(v);
            free(l);
            *current = -1;
            return -1;
        }
        strlcpy(v[n], m.value, sizeof v[0]);
        strlcpy(l[n], m.label[0] ? m.label : m.value, sizeof l[0]);
        if (!strcmp(m.value, now)) *current = n;
    }
    *value = v;
    *label = l;
    return n;
}

// --- the machine's settings (users D3b) -------------------------------

int usetting_needs_admin_flags(uint32_t sflags) {
    if ((sflags & SETTING_ABI_SF_PERSON) || geteuid() == 0) return 0;
    return !((sflags & SETTING_ABI_SF_SEAT) && at_seat());
}

int usetting_needs_admin(const struct setting_msg *info) {
    return info && usetting_needs_admin_flags(info->sflags);
}

void usetting_value_label(const char *name, const char *value, char *out, size_t cap) {
    if (!out || !cap) return;
    snprintf(out, cap, "%s", value ? value : "");
    struct setting_msg m;
    int index = usetting_find(name, &m);
    if (index < 0 || m.type != SETTING_ABI_TYPE_ENUM || !value) {
        if (index >= 0 && m.type == SETTING_ABI_TYPE_INT && m.unit[0] && value && value[0])
            snprintf(out, cap, "%s %s", value, m.unit);
        return;
    }
    for (uint32_t n = 0; ; n++) {
        memset(&m, 0, sizeof m);
        m.op = SETTING_OP_CHOICE;
        m.index = (uint32_t)index;
        m.choice = n;
        if (usetting_dispatch(&m) != 0) return;
        if (!strcmp(m.value, value)) {
            if (m.label[0]) snprintf(out, cap, "%s", m.label);
            return;
        }
    }
}

static int apply_batch(const struct usetting_change *c, int n);

int usetting_apply_admin(const struct usetting_change *c, int n) {
    if (!c || n <= 0) { errno = EINVAL; return -1; }
    // A prompt each UPRIV_PROMPT_ROWS changes: what one dialog shows whole.
    for (int at = 0; at < n; at += UPRIV_PROMPT_ROWS)
        if (apply_batch(c + at, n - at < UPRIV_PROMPT_ROWS ? n - at : UPRIV_PROMPT_ROWS) < 0) return -1;
    return 0;
}

static int apply_batch(const struct usetting_change *c, int n) {
    // name, "=value" or "-", per change -- UPRIV_ACT_SETTINGS.
    const char **args = calloc((size_t)n * 2 + 1, sizeof *args);
    char **vals = calloc((size_t)n, sizeof *vals);
    int rc = -1;
    if (!args || !vals) { errno = ENOMEM; goto out; }
    for (int i = 0; i < n; i++) {
        if (!c[i].name) { errno = EINVAL; goto out; }
        size_t k = c[i].value ? strlen(c[i].value) + 2 : 2;
        if (!(vals[i] = malloc(k))) { errno = ENOMEM; goto out; }
        if (c[i].value) snprintf(vals[i], k, "=%s", c[i].value);
        else snprintf(vals[i], k, "-");
        args[i * 2] = c[i].name;
        args[i * 2 + 1] = vals[i];
    }
    rc = upriv_action(UPRIV_ACT_SETTINGS, args, 0);
out:;
    int e = errno;
    if (vals) for (int i = 0; i < n; i++) free(vals[i]);
    free(vals);
    free(args);
    errno = e;
    return rc;
}

// --- a sign-in (users D3c) ---------------------------------------------

#define LAYOUTS_NAME "keyboard.layouts"
#define ACTIVE_LAYOUT "system.keyboard.layout"

int usetting_session_apply(void) {
    uint32_t gen = 0;
    int kcount = kernel_count(&gen), n = 0;
    char first[SETTING_ABI_VALUE_MAX] = "";
    struct person_scratch *w = malloc(sizeof *w);
    if (!w) return 0;
    struct setting_msg *m = &w->info, *a = &w->a;
    for (int i = 0; i < kcount; i++) {
        memset(m, 0, sizeof *m);
        m->op = SETTING_OP_INFO;
        m->index = (uint32_t)i;
        if (sys_setting(m) != 0 || !(m->sflags & SETTING_ABI_SF_PERSON)) continue;
        if (uconf_user_path(m->file, w->path, sizeof w->path) != 1) continue;
        memset(a, 0, sizeof *a);
        if (!uconf_get(w->path, m->name, a->value, sizeof a->value) || !a->value[0]) continue;
        a->op = SETTING_OP_APPLY;
        snprintf(a->name, sizeof a->name, "%s.%s", m->ns, m->name);
        if (sys_setting(a) != 0 || a->result == SETTING_INVALID) {
            fprintf(stderr, "settings: your %s (%s) was refused -- the machine's stays\n",
                    a->name, a->value);
            continue;
        }
        n++;
        if (!strcmp(m->ns, "system") && !strcmp(m->name, LAYOUTS_NAME)) {
            size_t len = strcspn(a->value, ",");
            if (len < sizeof first) { memcpy(first, a->value, len); first[len] = '\0'; }
        }
    }
    free(w);
    // A sign-in types in the person's FIRST layout, as Windows starts with
    // the default input language; the active one is the seat's, unwritten.
    if (first[0]) usetting_set(ACTIVE_LAYOUT, first);
    return n;
}
