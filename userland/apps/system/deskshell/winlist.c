// See winlist.h.
#include "winlist.h"
#include "ui/uapp.h"
#include "win_proto.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct win_view_list g_list;

const struct win_view_list *winlist(void) { return &g_list; }

// The ranks given out from past the highest, in the order asked; every row not
// named after them, in its order -- toywm's taskbar_order_button()'s rule.
void winlist_order(const uint32_t *starters, const uint8_t *grouped, int n) {
    uint32_t next = 1;
    for (int i = 0; i < g_list.count; i++)
        if (g_list.r[i].rank >= next) next = g_list.r[i].rank + 1;
    uint32_t first = next;
    for (int k = 0; k < n; k++) {
        int s = -1;
        for (int i = 0; i < g_list.count && s < 0; i++)
            if (g_list.r[i].open_seq == starters[k]) s = i;
        if (s < 0) continue;
        uint32_t group = g_list.r[s].group;
        for (int i = 0; i < g_list.count; i++)   // in their order: the rows are in rank order
            if (i == s || (grouped[k] && g_list.r[i].group == group && g_list.r[i].rank < first))
                g_list.r[i].rank = next++;
    }
    for (int i = 0; i < g_list.count; i++)
        if (g_list.r[i].rank < first) g_list.r[i].rank = next++;
    // Insertion sort by rank: a strip's worth of rows.
    for (int i = 1; i < g_list.count; i++) {
        struct win_view_row r = g_list.r[i];
        int j = i;
        for (; j > 0 && g_list.r[j - 1].rank > r.rank; j--) g_list.r[j] = g_list.r[j - 1];
        g_list.r[j] = r;
    }
}

void winlist_predict_click(uint32_t seq) {
    int k = -1;
    for (int i = 0; i < g_list.count; i++)
        if (g_list.r[i].open_seq == seq) k = i;
    if (k < 0) return;
    struct win_view_row *r = &g_list.r[k];
    if ((r->flags & WIN_VIEW_FOCUSED) && !(r->flags & WIN_VIEW_MINIMIZED)) {
        r->flags = (r->flags & ~WIN_VIEW_FOCUSED) | WIN_VIEW_MINIMIZED;
        return;
    }
    for (int i = 0; i < g_list.count; i++) g_list.r[i].flags &= ~WIN_VIEW_FOCUSED;
    r->flags = (r->flags & ~WIN_VIEW_MINIMIZED) | WIN_VIEW_FOCUSED;
}

// The shell is the compositor's child (toywm's wm_shell.c starts it).
int winlist_event(const struct win_event *ev) {
    if (ev->type != WIN_EV_SHELL_NEWS || ev->a != WIN_SHELL_NEWS_WINDOWS) return 0;
    win_view_read((int)getppid(), ev->mods, &g_list);
    return 1;
}

// --- `diag start windows` and `diag start win` ----------------------------------

static char *g_out;
static int g_len, g_cap;

static void put(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void put(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_out + g_len, (size_t)(g_cap - g_len), fmt, ap);
    va_end(ap);
    g_len = n < 0 ? g_len : n >= g_cap - g_len ? g_cap - 1 : g_len + n;
}

// A JSON string's contents: a title may hold anything.
static void put_str(const char *s) {
    for (; *s && g_len < g_cap - 8; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') put("\\%c", c);
        else if (c < 0x20) put("\\u%04x", c);
        else g_out[g_len++] = (char)c;
    }
    g_out[g_len] = 0;
}

static const char *TF(uint32_t v) { return v ? "true" : "false"; }

int winlist_report(char *out, int cap) {
    g_out = out;
    g_cap = cap;
    g_len = 0;
    put("{\"gen\":%u,\"serial\":%u,\"windows\":[", g_list.gen, g_list.serial);
    for (int i = 0; i < g_list.count; i++) {
        const struct win_view_row *r = &g_list.r[i];
        put("%s{\"seq\":%u,\"rank\":%u,\"title\":\"", i ? "," : "", r->open_seq, r->rank);
        put_str(r->title);
        put("\",\"app_id\":\"");
        put_str(r->app_id);
        put("\",\"app_key\":\"");
        put_str(r->app_key);
        put("\",\"path\":\"");
        put_str(r->path);
        put("\",\"focused\":%s,\"minimized\":%s,\"above\":%s,\"attention\":%s,\"attention_ns\":%llu,"
            "\"progress\":%d,\"permille\":%d,\"badge\":%d}",
            TF(r->flags & WIN_VIEW_FOCUSED), TF(r->flags & WIN_VIEW_MINIMIZED), TF(r->flags & WIN_VIEW_ABOVE),
            TF(r->flags & WIN_VIEW_ATTENTION), (unsigned long long)r->attention_ns, r->progress, r->permille,
            r->badge);
    }
    put("]}\r\n");
    return g_len;
}

int winlist_lever(const char *args, char *out, int cap) {
    static const struct { const char *name; int what; } OP[] = {
        { "click", WIN_SHELL_WIN_CLICK },       { "activate", WIN_SHELL_WIN_ACTIVATE },
        { "minimize", WIN_SHELL_WIN_MINIMIZE }, { "close", WIN_SHELL_WIN_CLOSE },
        { "close_app", WIN_SHELL_WIN_CLOSE_APP },
    };
    if (!strcmp(args, "rects")) {
        for (int i = 0; i < g_list.count; i++) uapp_shell_win_rect(g_list.r[i].open_seq, i == 0, 100 * i, 0, 100, 40);
        return snprintf(out, (size_t)cap, "{\"sent\":%d}\r\n", g_list.count);
    }
    char name[16];
    unsigned seq;
    if (sscanf(args, "%15s %u", name, &seq) != 2) return snprintf(out, (size_t)cap, "{\"error\":\"usage\"}\r\n");
    for (unsigned k = 0; k < sizeof OP / sizeof OP[0]; k++) {
        if (strcmp(name, OP[k].name)) continue;
        uapp_shell_win(OP[k].what, seq);
        return snprintf(out, (size_t)cap, "{\"sent\":\"%s\",\"seq\":%u}\r\n", name, seq);
    }
    return snprintf(out, (size_t)cap, "{\"error\":\"no such op\"}\r\n");
}
