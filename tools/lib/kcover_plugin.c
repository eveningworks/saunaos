// Kernel coverage for the GUI suite's input cache: a QEMU TCG plugin that
// writes the guest address of every kernel block QEMU TRANSLATES -- once
// each, at translation time, never per execution -- so a tool's cache
// entry can name the kernel objects its guest ran (tools/lib/kcover.py,
// tools/lib/fsdeps_cache.py). Built on demand into build/kcover.so.
//
//   -plugin build/kcover.so,out=DIR,lo=0x..,hi=0x..,start=0x..,ret=0x..
//
// writes DIR/<qemu pid>.kcov, one line per event:
//   B          the kernel's entry (`start`) was translated: a boot begins
//   D <hex>    the KASLR delta of this boot, read from RAX at `ret` (the
//              instruction after boot.asm's `call kernel_relocate_boot`)
//   <hex>      a block's first and last instruction address in [lo, hi)
// A block before its boot's D line ran at the link address.
//
// THE TRAP: a guest is stopped with SIGTERM or SIGKILL, so nothing is
// buffered -- each line is one write(2) as it is found. Nothing is
// recorded before the first B (firmware, GRUB), and the set of addresses
// already written is cleared at each B and D: the same address means
// another object once the image has moved, and a reboot moves it anew.
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

static int out_fd = -1;
static uint64_t lo, hi, start_pc, ret_pc;
static int recording;                 // set at the first B
static GHashTable *seen;              // addresses written since the last B
static GMutex lock;                   // MTTCG: vCPU threads translate concurrently
static struct qemu_plugin_register *rax;

static void emit(const char *line, size_t n) {
    while (n > 0) {
        ssize_t w = write(out_fd, line, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return;
        }
        line += w;
        n -= (size_t)w;
    }
}

static void note_pc(uint64_t pc) {   // under `lock`
    if (pc < lo || pc >= hi) return;
    if (g_hash_table_contains(seen, GSIZE_TO_POINTER(pc))) return;
    g_hash_table_add(seen, GSIZE_TO_POINTER(pc));
    char buf[24];
    int n = snprintf(buf, sizeof buf, "%" PRIx64 "\n", pc);
    emit(buf, (size_t)n);
}

static void at_ret(unsigned int vcpu, void *udata) {
    (void)vcpu;
    (void)udata;
    char buf[32];
    int n;
    GByteArray *b = g_byte_array_new();
    if (rax && qemu_plugin_read_register(rax, b) && b->len >= 8) {
        uint64_t v;
        memcpy(&v, b->data, 8);   // target order: x86 is little-endian, as is every host this runs on
        n = snprintf(buf, sizeof buf, "D %" PRIx64 "\n", v);
    } else {
        n = snprintf(buf, sizeof buf, "D ?\n");
    }
    g_byte_array_free(b, TRUE);
    g_mutex_lock(&lock);
    g_hash_table_remove_all(seen);    // an address now means link + delta, not link
    emit(buf, (size_t)n);
    g_mutex_unlock(&lock);
}

static void tb_trans(struct qemu_plugin_tb *tb, void *udata) {
    (void)udata;
    size_t n = qemu_plugin_tb_n_insns(tb);
    if (n == 0) return;
    uint64_t first = qemu_plugin_tb_vaddr(tb);
    uint64_t last = qemu_plugin_insn_vaddr(qemu_plugin_tb_get_insn(tb, n - 1));
    if (ret_pc >= first && ret_pc <= last) {
        for (size_t i = 0; i < n; i++) {
            struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
            if (qemu_plugin_insn_vaddr(insn) == ret_pc)
                qemu_plugin_register_vcpu_insn_exec_cb(insn, at_ret, QEMU_PLUGIN_CB_R_REGS, NULL);
        }
    }
    g_mutex_lock(&lock);
    if (first == start_pc) {
        g_hash_table_remove_all(seen);
        recording = 1;
        emit("B\n", 2);
    }
    if (recording) {
        note_pc(first);
        note_pc(last);
    }
    g_mutex_unlock(&lock);
}

static void vcpu_init(unsigned int vcpu, void *udata) {
    (void)vcpu;
    (void)udata;
    if (rax) return;
    GArray *regs = qemu_plugin_get_registers();
    for (guint i = 0; regs && i < regs->len; i++) {
        qemu_plugin_reg_descriptor *r = &g_array_index(regs, qemu_plugin_reg_descriptor, i);
        if (strcmp(r->name, "rax") == 0) {
            rax = r->handle;
            break;
        }
    }
    if (regs) g_array_free(regs, TRUE);
}

static int parse_u64(const char *s, uint64_t *v) {
    char *end;
    errno = 0;
    *v = strtoull(s, &end, 0);
    return errno == 0 && end != s && *end == '\0';
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                           int argc, char **argv) {
    (void)info;
    const char *dir = NULL;
    int ok = 1;
    for (int i = 0; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) { ok = 0; break; }
        *eq = '\0';
        const char *k = argv[i], *v = eq + 1;
        if (strcmp(k, "out") == 0) dir = v;
        else if (strcmp(k, "lo") == 0) ok &= parse_u64(v, &lo);
        else if (strcmp(k, "hi") == 0) ok &= parse_u64(v, &hi);
        else if (strcmp(k, "start") == 0) ok &= parse_u64(v, &start_pc);
        else if (strcmp(k, "ret") == 0) ok &= parse_u64(v, &ret_pc);
        else ok = 0;
    }
    if (!ok || !dir || hi <= lo || !start_pc || !ret_pc) {
        fprintf(stderr, "kcover: needs out=DIR,lo=,hi=,start=,ret=\n");
        return -1;
    }
    char path[4096];
    snprintf(path, sizeof path, "%s/%ld.kcov", dir, (long)getpid());
    out_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    if (out_fd < 0) {
        fprintf(stderr, "kcover: %s: %s\n", path, strerror(errno));
        return -1;
    }
    seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    emit("V1\n", 3);
    qemu_plugin_register_vcpu_init_cb(id, vcpu_init, NULL);
    qemu_plugin_register_vcpu_tb_trans_cb(id, tb_trans, NULL);
    return 0;
}
