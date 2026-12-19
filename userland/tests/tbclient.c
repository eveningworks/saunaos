// A window whose taskbar button a test drives, for taskbar_progress_test
// and attention_test:
// `tbclient [title]`. Every 100 ms it reads /tmp/tbclient.<pid>.cmd, and
// does each line whose SERIAL is past the last one done -- the file is
// root's, APPENDED to by the debug console, and this client may not
// delete it, so a line is run once by its number, not by going away:
//   SERIAL p STATE PERMILLE   uapp_taskbar_progress() (a WIN_PROGRESS_*)
//   SERIAL b N                uapp_taskbar_badge()
//   SERIAL f                  uapp_taskbar_finished()
//   SERIAL a                  uapp_request_attention()
//   SERIAL q                  quit
// and prints "tbclient: did <line>" once the line is done.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "ui/uapp.h"
#include "ui/ugfx.h"

static char g_cmd[64];
static int g_done;   // the last serial run

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    (void)a;
    ugfx_fill(uapp_surface(d), 0xFFFFFF);
}

static void run_line(struct uapp *a, char *line) {
    int serial = 0, at = 0, x = 0, y = 0;
    if (sscanf(line, "%d %n", &serial, &at) != 1 || serial <= g_done) return;
    g_done = serial;
    const char *c = line + at;
    if (sscanf(c, "p %d %d", &x, &y) == 2) uapp_taskbar_progress(a, x, y);
    else if (sscanf(c, "b %d", &x) == 1) uapp_taskbar_badge(a, x);
    else if (c[0] == 'f') uapp_taskbar_finished(a);
    else if (c[0] == 'a') uapp_request_attention(a);
    else if (c[0] == 'q') uapp_quit(a, 0);
    else { printf("tbclient: unknown %s\n", line); return; }
    printf("tbclient: did %s\n", line);
}

static int on_tick(struct uapp *a) {
    FILE *f = fopen(g_cmd, "r");
    if (!f) return 0;
    char line[64];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0]) run_line(a, line);
    }
    fclose(f);
    fflush(stdout);
    return 0;
}

static void on_open(struct uapp *a) {
    (void)a;
    printf("tbclient: ready, commands in %s\n", g_cmd);
    fflush(stdout);
}

int main(int argc, char **argv) {
    snprintf(g_cmd, sizeof g_cmd, "/tmp/tbclient.%d.cmd", (int)getpid());
    struct uapp_desc desc = {
        .title   = argc > 1 ? argv[1] : "Taskbar client",
        .app_id  = "tbclient",
        .w       = 360,
        .h       = 160,
        .x       = 240,
        .y       = 120,
        .tick_ms = 100,
        .on_open = on_open,
        .on_draw = on_draw,
        .on_tick = on_tick,
    };
    return uapp_run(&desc);
}
