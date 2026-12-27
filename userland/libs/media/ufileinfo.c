// See ufileinfo.h.
#include "media/ufileinfo.h"
#include "base/ulistdir.h"
#include "media/uvid.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kpath.h"
#include "base/human.h"
#include "base/ufiletype.h"
#include "base/ufile.h"
#include "media/uimg.h"
#include "base/utags.h"
#include "base/uopen.h"
#include "base/uiso.h"
#include "base/udrive.h"
#include "query_abi.h"

#define HEAD_BYTES (64 * 1024)   // a JPEG's SOF, a PNG's IHDR and a QOI header all sit well inside it

// --- the folder walk: a list of folders still to read, not recursion ---------
//
// The last one found is read first, so the list holds a branch and its
// siblings and not a whole level of a wide tree. Each knows which of the
// folder's own folders it is under (`sub`, -1 the folder itself).

static struct todo { char *path; int sub; } *g_todo;
static int g_ntodo, g_todo_cap;
static struct ufi_share *g_subs;             // `name` owned here
static int g_nsubs;
static char (*g_mounts)[sizeof ((struct query_fsinfo *)0)->point];   // the mount points when the walk began
static int g_nmounts;

static void walk_reset(void) {
    while (g_ntodo) free(g_todo[--g_ntodo].path);
    while (g_nsubs) free((char *)g_subs[--g_nsubs].name);
}

static void push(struct ufileinfo *fi, const char *path, int sub) {
    if (g_ntodo == g_todo_cap) {
        int cap = g_todo_cap ? 2 * g_todo_cap : 64;
        struct todo *g = realloc(g_todo, sizeof *g * (size_t)cap);
        if (!g) { fi->overflow = 1; return; }
        g_todo = g;
        g_todo_cap = cap;
    }
    char *p = strdup(path);
    if (!p) { fi->overflow = 1; return; }
    g_todo[g_ntodo++] = (struct todo){ p, sub };
}

static void read_mounts(void) {
    struct query_fsinfo q;
    g_nmounts = 0;
    QUERY_FOREACH(QUERY_FSINFO, q, i) {
        if (!(q.flags & QUERY_FS_MOUNTED)) continue;
        void *g = realloc(g_mounts, sizeof *g_mounts * (size_t)(g_nmounts + 1));
        if (!g) return;
        g_mounts = g;
        strlcpy(g_mounts[g_nmounts++], q.point, sizeof *g_mounts);
    }
}

static int is_mount(const char *path) {
    for (int i = 0; i < g_nmounts; i++) if (!strcmp(g_mounts[i], path)) return 1;
    return 0;
}

static int add_sub(const char *name) {
    struct ufi_share *g = realloc(g_subs, sizeof *g * (size_t)(g_nsubs + 1));
    if (!g) return -1;
    g_subs = g;
    char *n = strdup(name);
    if (!n) return -1;
    g_subs[g_nsubs] = (struct ufi_share){ n, 0 };
    return g_nsubs++;
}

int ufileinfo_walk(struct ufileinfo *fi, int steps) {
    for (; steps > 0 && g_ntodo > 0; steps--) {
        struct todo t = g_todo[--g_ntodo];
        int top = t.sub < 0 && !strcmp(t.path, fi->path);
        // A directory gone mid-walk is left out silently: the rest of
        // the total is still right.
        struct ulist_entry *ents = 0;
        int n = ulistdir(t.path, &ents);
        for (int i = 0; i < n; i++) {
            char child[UFI_PATH];
            if (!k_path_join(t.path, ents[i].name, child, sizeof child)) { fi->overflow = 1; continue; }
            if (ents[i].is_dir) {
                fi->dirs++;
                if (is_mount(child)) continue;   // another volume's: not what this one holds
                push(fi, child, top ? add_sub(ents[i].name) : t.sub);
            } else {
                fi->files++;
                fi->bytes += ents[i].size;
                if (t.sub >= 0) g_subs[t.sub].bytes += ents[i].size;
            }
        }
        free(ents);
        free(t.path);
    }
    fi->walking = g_ntodo > 0;
    return fi->walking;
}

int ufileinfo_shares(const struct ufileinfo *fi, struct ufi_share *out, int most, unsigned long long *rest, int *all) {
    int n = 0;
    for (int i = 0; i < g_nsubs; i++) {
        int at = n;
        while (at > 0 && out[at - 1].bytes < g_subs[i].bytes) at--;
        if (at >= most) continue;
        if (n < most) n++;
        for (int k = n - 1; k > at; k--) out[k] = out[k - 1];
        out[at] = g_subs[i];
    }
    unsigned long long left = fi->bytes;
    for (int i = 0; i < n; i++) left -= out[i].bytes;
    if (rest) *rest = left;
    if (all) *all = g_nsubs;
    return n;
}

// --- the facts ---------------------------------------------------------------

// The mount holding `path`: the longest mount point that prefixes it.
static void volume(struct ufileinfo *fi) {
    struct query_fsinfo q;
    int best = -1;
    fi->vol_point[0] = fi->vol_fs[0] = 0;
    QUERY_FOREACH(QUERY_FSINFO, q, i) {
        if (!(q.flags & QUERY_FS_MOUNTED)) continue;
        int n = (int)strlen(q.point);
        int under = !strncmp(fi->path, q.point, (size_t)n) &&
                    (n == 1 || fi->path[n] == '/' || fi->path[n] == 0);
        if (!under || n <= best) continue;
        best = n;
        strlcpy(fi->vol_point, q.point, sizeof fi->vol_point);
        strlcpy(fi->vol_fs, q.name, sizeof fi->vol_fs);
        fi->vol_total = q.total_bytes;
        fi->vol_used = q.used_bytes;
    }
}

static void headers(struct ufileinfo *fi) {
    if (fi->icon && !strcmp(fi->icon, "file-video")) {
        struct uvid_info in;
        if (uvid_load_info(fi->path, &in) != 0) return;
        fi->vid_w = in.w;
        fi->vid_h = in.h;
        fi->length_ms = in.ms;
        if (in.fps_num && in.fps_den) fi->vid_fps100 = (uint32_t)(100ull * in.fps_num / in.fps_den);
        strlcpy(fi->vid_detail, in.detail, sizeof fi->vid_detail);
        strlcpy(fi->vid_audio, in.audio, sizeof fi->vid_audio);
        return;
    }
    static uint8_t head[HEAD_BYTES];
    size_t n = ufile_read_head(fi->path, head, sizeof head);
    struct uimg_info info;
    if (n && uimg_info(head, n, &info) == 0) {
        fi->img_w = info.w;
        fi->img_h = info.h;
        strlcpy(fi->img_format, info.format ? info.format : "", sizeof fi->img_format);
        strlcpy(fi->img_detail, info.detail, sizeof fi->img_detail);
        return;
    }
    struct utags t;
    memset(&t, 0, sizeof t);
    if (utags_read(fi->path, &t, 0) > 0) {
        fi->has_tags = 1;
        strlcpy(fi->title, t.title, sizeof fi->title);
        strlcpy(fi->artist, t.artist, sizeof fi->artist);
        strlcpy(fi->album, t.album, sizeof fi->album);
        fi->length_ms = t.length_ms;
    }
    utags_free(&t);
}

// The X-Details answers last asked, by path and when it changed: moving
// back and forth over a folder of programs asks each once.
#define DETAILS_KEPT 32
static struct { char *path, *text; struct rtc_time when; uint64_t size; } g_det[DETAILS_KEPT];
static int g_det_next;

static const char *details(const char *path, const struct sys_stat *st) {
    for (int i = 0; i < DETAILS_KEPT; i++)
        if (g_det[i].path && !strcmp(g_det[i].path, path) && g_det[i].size == st->size &&
            !memcmp(&g_det[i].when, &st->modified, sizeof st->modified))
            return g_det[i].text;
    char *text = uopen_details(path), *copy = strdup(path);
    if (!copy) { free(text); return 0; }
    int k = g_det_next++ % DETAILS_KEPT;
    free(g_det[k].path);
    free(g_det[k].text);
    g_det[k].path = copy;
    g_det[k].text = text;
    g_det[k].when = st->modified;
    g_det[k].size = st->size;
    return text;
}

int ufileinfo_load(struct ufileinfo *fi, const char *path, unsigned what) {
    memset(fi, 0, sizeof *fi);
    strlcpy(fi->path, path, sizeof fi->path);
    strlcpy(fi->name, (path[0] == '/' && !path[1]) ? "/" : k_path_basename(path), sizeof fi->name);
    if (!k_path_dirname(path, fi->dir, sizeof fi->dir)) fi->dir[0] = 0;
    fi->ok = sys_stat(path, &fi->st) == 0;
    int is_dir = fi->ok && fi->st.is_dir;
    fi->type = ufiletype_name(fi->name, is_dir);
    fi->icon = ufiletype_icon(fi->name, is_dir);
    volume(fi);
    if (!fi->ok) return 0;
    if (!is_dir) {
        if (what & UFI_OPENS) {
            struct uopen_app *apps;
            int cur;
            int n = uopen_apps_for(path, &apps, &cur);
            if (n > 0 && cur >= 0) strlcpy(fi->opens, apps[cur].name, sizeof fi->opens);
            uopen_apps_free(apps, n);
        }
        // Only what the extension calls a picture or a sound is read: the
        // details pane asks on every selection, and a binary's 64 KiB and
        // a tag scan per keypress made scrolling /bin paint half frames.
        int media = fi->icon && (!strcmp(fi->icon, "file-image") || !strcmp(fi->icon, "file-audio") ||
                                 !strcmp(fi->icon, "file-video"));
        if ((what & UFI_HEADERS) && media) headers(fi);
        // A disc image: one sector read for its label, and the mount table.
        if ((what & UFI_HEADERS) && fi->icon && !strcmp(fi->icon, "drive-cd") &&
            uiso_label(path, fi->disc_label, sizeof fi->disc_label) == 0) {
            fi->disc = 1;
            udrive_image_point(path, fi->disc_point, sizeof fi->disc_point);
        }
        if (what & UFI_DETAILS) fi->details = details(path, &fi->st);
    } else if (what & UFI_WALK) {
        walk_reset();
        read_mounts();
        push(fi, path, -1);
        fi->walking = 1;
    }
    return 1;
}

void ufileinfo_size_text(const struct ufileinfo *fi, char *out, int cap) {
    unsigned long long n = fi->st.is_dir ? fi->bytes : fi->st.size;
    char h[24], b[32];
    human_size(h, sizeof h, n);
    // Thousands grouped, as Explorer writes the exact figure.
    char raw[24];
    int len = snprintf(raw, sizeof raw, "%llu", n), k = 0;
    for (int i = 0; i < len; i++) {
        if (i && (len - i) % 3 == 0) b[k++] = ',';
        b[k++] = raw[i];
    }
    b[k] = 0;
    snprintf(out, (size_t)cap, "%s%s (%s byte%s)", fi->overflow ? "at least " : "", h, b, n == 1 ? "" : "s");
}

int ufileinfo_rename(struct ufileinfo *fi, const char *newname, const char **why) {
    if (!*newname || strchr(newname, '/')) { *why = "a name may not be empty or contain /"; return -1; }
    if (!strcmp(newname, fi->name)) return 0;
    char to[UFI_PATH];
    if (!k_path_join(fi->dir, newname, to, sizeof to)) { *why = "that name is too long"; return -1; }
    struct sys_stat st;
    if (sys_stat(to, &st) == 0) { *why = "something with that name is already there"; return -1; }
    if (sys_rename(fi->path, to) < 0) { *why = sys_strerror(sys_errno()); return -1; }
    char keep[UFI_PATH];
    strlcpy(keep, to, sizeof keep);
    int walk = fi->st.is_dir;
    struct ufileinfo was = *fi;
    // A folder's count is still true under its new name -- one still being made is begun again there.
    ufileinfo_load(fi, keep, UFI_HEADERS | UFI_OPENS | (walk && was.walking ? UFI_WALK : 0));
    if (walk && !was.walking) { fi->files = was.files; fi->dirs = was.dirs; fi->bytes = was.bytes;
                fi->walking = was.walking; fi->overflow = was.overflow; }
    return 0;
}

int ufileinfo_chmod(struct ufileinfo *fi, unsigned mode, const char **why) {
    if (sys_chmod(fi->path, mode & 07777) < 0) { *why = sys_strerror(sys_errno()); return -1; }
    sys_stat(fi->path, &fi->st);
    return 0;
}
