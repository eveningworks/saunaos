// See base/ustale.h.
#include "base/ustale.h"
#include "base/ugrow.h"
#include "rt/sys.h"
#include <string.h>
#include <sys/stat.h>

static int path_of(int pid, char *out, size_t cap) {
    struct query_procpath r;
    QUERY_FOREACH(QUERY_PROCPATH, r, i) {
        if (r.pid != pid) continue;
        if (strlen(r.path) >= cap) return 0;
        memcpy(out, r.path, strlen(r.path) + 1);
        return out[0] == '/';
    }
    return 0;
}

// A missing file counts: an update that stopped shipping a program removes it.
static int replaced(const struct proc_info *pi, const char *path) {
    struct stat st;
    return stat(path, &st) != 0 || (uint64_t)st.st_ino != pi->exe_ino;
}

static int candidate(const struct proc_info *pi) {
    return pi->pid > 0 && pi->tgid == pi->pid && pi->exe_ino &&
           pi->state != PROC_STATE_ZOMBIE && pi->state != PROC_STATE_UNUSED &&
           !(pi->flags & PROC_INFO_F_KTHREAD);
}

int ustale_list(struct ustale **list, int *cap) {
    struct proc_info pi;
    int n = 0;
    // ZEROED EACH TIME: an older kernel fills less of it (kernel.old booted
    // under this userland), and what it leaves must read as "not known".
    for (int slot = 0; memset(&pi, 0, sizeof pi), sys_proc_info(slot, &pi) == 0; slot++) {
        char path[QUERY_PROCPATH_MAX];
        if (!candidate(&pi) || !path_of(pi.pid, path, sizeof path) || !replaced(&pi, path)) continue;
        if (!UGROW(*list, *cap, n + 1)) return -1;
        struct ustale *s = &(*list)[n++];
        memset(s, 0, sizeof *s);
        s->pid = pi.pid;
        s->ppid = pi.ppid;
        s->pgid = pi.pgid;
        s->uid = pi.uid;
        memcpy(s->name, pi.name, sizeof s->name);
        memcpy(s->path, path, sizeof s->path);
    }
    return n;
}

int ustale_pid(int pid) {
    struct proc_info pi;
    char path[QUERY_PROCPATH_MAX];
    for (int slot = 0; memset(&pi, 0, sizeof pi), sys_proc_info(slot, &pi) == 0; slot++)
        if (pi.pid == pid)
            return candidate(&pi) && path_of(pid, path, sizeof path) && replaced(&pi, path);
    return 0;
}
