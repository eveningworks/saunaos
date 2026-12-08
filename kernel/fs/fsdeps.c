// Every path this boot named, each once: kernel/include/kernel/fsdeps.h.
//
// The list is ONE append-only text ("path\n" a line) plus an open-
// addressed set of offsets into it, so a path stat()ed a million times by
// a polling test costs one probe after the first. A reader copies out of
// the text by position, and an append never changes what came before, so
// a read racing a note is still a prefix of a later read.
//
// Growing allocates with the lock DROPPED (the caller may be anywhere a
// syscall resolves a path) and retries; a failed allocation marks the
// list incomplete rather than dropping a path silently.
#include "fsdeps.h"
#include "errno.h"
#include "heap.h"
#include "multiboot.h"
#include "spinlock.h"
#include "string.h"
#include "syscall_abi.h"  // SYS_WRITE_MAX
#include "vmm.h"

static int g_on;              // 0 not yet asked, 1 on, -1 off
static struct fsdeps g_deps;  // this boot's

#define INCOMPLETE "!incomplete\n"

// Decided at the first path rather than by an initcall: the filesystem
// is asked about paths before the initcall levels run. Racing first
// callers both read the same command line.
int fsdeps_on(void) {
    int on = __atomic_load_n(&g_on, __ATOMIC_RELAXED);
    if (!on) {
        char v[8];
        on = multiboot_cmdline_value("fsdeps=", v, sizeof v) && !k_strcmp(v, "1") ? 1 : -1;
        __atomic_store_n(&g_on, on, __ATOMIC_RELAXED);
    }
    return on > 0;
}

// The slot holding `path` (length n), or the empty slot it would go in.
static uint32_t probe(const uint32_t *set, uint32_t cap, const char *text,
                      const char *path, size_t n) {
    uint32_t i = k_fnv1a(path, n) & (cap - 1);
    for (;; i = (i + 1) & (cap - 1)) {
        uint32_t o = set[i];
        if (!o) return i;
        const char *s = text + o - 1;
        if (!k_memcmp(s, path, n) && s[n] == '\n') return i;
    }
}

// Appends `s` (n bytes + '\n') to the text; the caller checked the room.
static uint32_t append(struct fsdeps *d, const char *s, size_t n) {
    uint32_t at = (uint32_t)d->len;
    k_memcpy(d->text + d->len, s, n);
    d->text[d->len + n] = '\n';
    d->len += n + 1;
    return at;
}

// Marks the list untrustworthy, once. With the lock held and d->text
// allocated: every append leaves room for the marker, so it always fits.
// (With no text at all nothing was recorded, and an EMPTY list is refused.)
static void mark_incomplete(struct fsdeps *d) {
    if (d->incomplete || !d->text) return;
    append(d, INCOMPLETE, sizeof INCOMPLETE - 2);
    d->incomplete = 1;
}

// Grows to hold one more path of `n` bytes. With the lock NOT held.
// 0 when memory ran out.
static int grow(struct fsdeps *d, size_t n) {
    for (;;) {
        uint64_t fl = spin_lock_irqsave(&d->lock);
        uint64_t need_text = d->len + n + 1 + sizeof INCOMPLETE;
        int text_ok = need_text <= d->text_cap;
        int set_ok = d->set_cap && (uint64_t)(d->count + 1) * 4 <= (uint64_t)d->set_cap * 3;
        uint64_t text_cap = d->text_cap, set_cap = d->set_cap;
        spin_unlock_irqrestore(&d->lock, fl);
        if (text_ok && set_ok) return 1;

        uint64_t new_text_cap = text_cap;
        while (new_text_cap < need_text) new_text_cap = new_text_cap ? new_text_cap * 2 : 64 * 1024;
        uint32_t new_set_cap = set_ok ? (uint32_t)set_cap : (set_cap ? (uint32_t)set_cap * 2 : 4096);
        if (new_text_cap > UINT32_MAX) return 0;   // offsets are 32-bit

        char *text = text_ok ? 0 : kmalloc(new_text_cap);
        uint32_t *set = set_ok ? 0 : kzalloc((size_t)new_set_cap * sizeof *set);
        if ((!text_ok && !text) || (!set_ok && !set)) { kfree(text); kfree(set); return 0; }

        char *old_text = 0;
        uint32_t *old_set = 0;
        fl = spin_lock_irqsave(&d->lock);
        // Someone else may have grown it meanwhile; only grow what is still short.
        if (text && d->text_cap < new_text_cap) {
            if (d->len) k_memcpy(text, d->text, d->len);
            old_text = d->text;
            d->text = text;
            d->text_cap = new_text_cap;
            text = 0;
        }
        if (set && d->set_cap < new_set_cap) {
            for (uint32_t i = 0; i < d->set_cap; i++) {
                uint32_t o = d->set[i];
                if (!o) continue;
                const char *s = d->text + o - 1;
                size_t len = 0;
                while (s[len] != '\n') len++;
                set[probe(set, new_set_cap, d->text, s, len)] = o;
            }
            old_set = d->set;
            d->set = set;
            d->set_cap = new_set_cap;
            set = 0;
        }
        spin_unlock_irqrestore(&d->lock, fl);
        kfree(old_text); kfree(old_set); kfree(text); kfree(set);
    }
}

void fsdeps_note(const char *path) {
    if (fsdeps_on()) fsdeps_set_note(&g_deps, path);
}

void fsdeps_set_note(struct fsdeps *d, const char *path) {
    if (!path || !path[0]) return;
    size_t n = k_strlen(path);
    int odd = 0;
    for (size_t i = 0; i < n; i++) if (path[i] == '\n') odd = 1;

    // Until it is in, or memory runs out: another core may fill what a
    // grow made before this one retakes the lock, and that is no reason
    // to call the list incomplete.
    for (;;) {
        uint64_t fl = spin_lock_irqsave(&d->lock);
        if (odd) {
            // A newline would split the line: the list can no longer
            // name this path, so it no longer names every path.
            int have = d->text != 0;
            mark_incomplete(d);
            spin_unlock_irqrestore(&d->lock, fl);
            if (have || !grow(d, 0)) return;
            continue;
        }
        if (d->set_cap) {
            uint32_t i = probe(d->set, d->set_cap, d->text, path, n);
            if (d->set[i]) { spin_unlock_irqrestore(&d->lock, fl); return; }   // seen
            if (d->len + n + 1 + sizeof INCOMPLETE <= d->text_cap &&
                (uint64_t)(d->count + 1) * 4 <= (uint64_t)d->set_cap * 3) {
                d->set[i] = append(d, path, n) + 1;
                d->count++;
                spin_unlock_irqrestore(&d->lock, fl);
                return;
            }
        }
        spin_unlock_irqrestore(&d->lock, fl);
        if (!grow(d, n)) break;
    }
    uint64_t fl = spin_lock_irqsave(&d->lock);
    mark_incomplete(d);
    spin_unlock_irqrestore(&d->lock, fl);
}

// ---- /dev/fsdeps ------------------------------------------------------------

#define CHUNK 256

uint64_t fsdeps_set_copy(struct fsdeps *d, uint64_t pos, char *out, uint64_t want) {
    uint64_t fl = spin_lock_irqsave(&d->lock);
    uint64_t n = pos < d->len ? d->len - pos : 0;
    if (n > want) n = want;
    if (n) k_memcpy(out, d->text + pos, n);
    spin_unlock_irqrestore(&d->lock, fl);
    return n;
}

void fsdeps_set_free(struct fsdeps *d) {
    kfree(d->text);
    kfree(d->set);
    k_memset(d, 0, sizeof *d);
}

static int fsdeps_read(struct syscall_ctx *c, struct open_file *f, uint64_t ubuf, uint64_t len) {
    if (len > SYS_WRITE_MAX) len = SYS_WRITE_MAX;
    if (len && !vmm_validate_user_range(c->pml4, ubuf, len)) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    char chunk[CHUNK];
    uint64_t done = 0;
    while (done < len) {
        uint64_t want = len - done > CHUNK ? CHUNK : len - done;
        uint64_t pos = f->file.pos;
        uint64_t n = fsdeps_set_copy(&g_deps, pos, chunk, want);
        if (!n) break;
        if (!vmm_copy_to_user(c->pml4, ubuf + done, chunk, n)) {
            c->regs[14] = (uint64_t)(int64_t)-EFAULT;
            return 0;
        }
        f->file.pos = pos + n;
        done += n;
    }
    c->regs[14] = done;
    return 0;
}

static int fsdeps_write(struct syscall_ctx *c, struct open_file *f, uint64_t ubuf, uint64_t len) {
    (void)f; (void)ubuf; (void)len;
    c->regs[14] = (uint64_t)(int64_t)-EBADF;
    return 0;
}

static const struct fd_ops fsdeps_fd_ops = {
    .name = "fsdeps", .read = fsdeps_read, .write = fsdeps_write,
    .flags = FD_OPS_CHARDEV,
};

int fsdeps_open(const struct devnode *d, uint64_t pml4, enum fd_mode mode) {
    (void)d; (void)pml4; (void)mode;
    int di = fd_desc_alloc(&fsdeps_fd_ops, -1);
    return di >= 0 ? di : -ENFILE;
}
