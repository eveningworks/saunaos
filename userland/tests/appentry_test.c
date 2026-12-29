// lib/uappentry: the desktop's application entries, read in ring 3.
//
// Against the real /usr/wm/applications (a shipped entry must resolve by
// its Exec=) and against entries written here, for the shapes the shipped
// ones do not have: freedesktop's [Desktop Entry] section, arguments in
// Exec=, no Name=, and no Exec= at all.
#include <stdio.h>
#include <string.h>
#include "base/uappentry.h"
#include "base/ucomponent.h"
#include "base/usetting.h"
#include "base/utest.h"

static int write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    int ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok;
}

static int count(const struct uappentry *e, void *ctx) {
    int *n = ctx;
    if (e->exec[0] == '/') (*n)++;
    return 0;
}

static int saw_doom(const struct uappentry *e, void *ctx) {
    if (!strcmp(e->exec, "/bin/wm/apps/doom")) *(int *)ctx = 1;
    return 0;
}

// The GPL switch (base/ucomponent.h): off, the walk leaves out DOOM, a
// GPL-licensed optional component's app, and a lookup still finds it.
// The setting is put back as it was. A build with no DOOM (NOGPL=1)
// has nothing to hide, and checks nothing here.
static void gpl_switch(void) {
    struct uappentry e;
    if (!uappentry_find_exec("/bin/wm/apps/doom", &e)) return;
    uappentry_free(&e);
    char was[8] = "";
    usetting_get(UCOMPONENT_GPL_SETTING, was, sizeof was);
    int shown = 0, hidden = 0;
    usetting_set(UCOMPONENT_GPL_SETTING, "on");
    uappentry_each(saw_doom, &shown);
    usetting_set(UCOMPONENT_GPL_SETTING, "off");
    uappentry_each(saw_doom, &hidden);
    int found = uappentry_find_exec("/bin/wm/apps/doom", &e);
    if (found) uappentry_free(&e);
    usetting_set(UCOMPONENT_GPL_SETTING, was[0] ? was : "on");
    utest_check(shown, "with software.show_gpl on, the walk lists DOOM");
    utest_check(!hidden, "...and with it off, the walk leaves DOOM out");
    utest_check(found, "...while a lookup by its program still finds it");
}

int main(void) {
    utest_begin("appentry_test", "the desktop entry reader, in ring 3", 0);
    struct uappentry e;

    int hit = uappentry_find_exec("/bin/wm/apps/notepad", &e);
    utest_check(hit, "Notepad's entry is found by its Exec=");
    utest_checkf(hit && !strcmp(e.name, "Notepad") && !strcmp(e.stem, "notepad"),
                 "it reads Name= and the stem (name '%s', stem '%s')", hit ? e.name : "", hit ? e.stem : "");
    if (hit) uappentry_free(&e);
    utest_check(!uappentry_find_exec("/bin/no/such/program", &e), "an unknown program has no entry");

    int good = 0;
    int seen = uappentry_each(count, &good);
    utest_checkf(seen >= 10 && good == seen, "every entry walked names a program (%d of %d)", good, seen);
    gpl_switch();

    write_file("/tmp/ae_section.desktop",
               "[Desktop Entry]\nName=Sectioned\nExec=/bin/x --flag %f\nIcon=xicon\n");
    hit = uappentry_read("/tmp/ae_section.desktop", &e);
    utest_checkf(hit && !strcmp(e.exec, "/bin/x") && !strcmp(e.name, "Sectioned") &&
                 !strcmp(e.icon, "xicon"),
                 "a sectioned entry reads, and Exec= keeps only its program (exec '%s')", hit ? e.exec : "");
    utest_check(hit && e.args && !e.hidden, "...saying that it had arguments, and is not hidden");
    if (hit) uappentry_free(&e);

    // The desktop's own helper, by its shipped entry; an app's has no Background=.
    struct uappentry copy;
    hit = uappentry_find_exec("/bin/wm/system/desklets", &e);
    utest_check(hit && e.background && uappentry_copy(&copy, &e) && copy.background,
                "the desklet host's entry is a background program's, and so is its copy");
    if (hit) { uappentry_free(&e); uappentry_free(&copy); }
    hit = uappentry_find_exec("/bin/wm/apps/notepad", &e);
    utest_check(hit && !e.background, "...and Notepad's is not");
    utest_check(hit && !e.args && !e.hidden, "...nor hidden, and it starts Notepad with no arguments");
    if (hit) uappentry_free(&e);

    write_file("/tmp/ae_noname.desktop", "Exec=/bin/y\n");
    hit = uappentry_read("/tmp/ae_noname.desktop", &e);
    utest_checkf(hit && !strcmp(e.name, "ae_noname"), "no Name= falls back to the stem ('%s')", hit ? e.name : "");
    if (hit) uappentry_free(&e);

    // Exec= and the file name past the entry's old 96 and 32 bytes: whole.
    char longexec[200], longfile[300], body[300];
    memset(longexec, 'x', 150);
    memcpy(longexec, "/bin/", 5);
    longexec[150] = '\0';
    // On the disk: /tmp's ramfs holds a 47-byte name at most.
    snprintf(longfile, sizeof longfile, "/home/user/ae_%s.desktop", "a_rather_long_entry_name_past_thirty_two");
    snprintf(body, sizeof body, "Exec=%s %%f\n", longexec);
    utest_check(write_file(longfile, body), "an entry with a long Exec= is written");
    hit = uappentry_read(longfile, &e);
    utest_checkf(hit && !strcmp(e.exec, longexec) && !strcmp(e.stem, "ae_a_rather_long_entry_name_past_thirty_two"),
                 "a 150-byte Exec= and a 43-byte stem read whole (exec %d, stem '%s')",
                 hit ? (int)strlen(e.exec) : -1, hit ? e.stem : "");
    if (hit) uappentry_free(&e);
    remove(longfile);

    write_file("/tmp/ae_noexec.desktop", "Name=Nothing\n");
    utest_check(!uappentry_read("/tmp/ae_noexec.desktop", &e), "an entry with no Exec= is refused");
    utest_check(!uappentry_read("/tmp/ae_missing.desktop", &e), "a missing file is refused");

    remove("/tmp/ae_section.desktop");
    remove("/tmp/ae_noname.desktop");
    remove("/tmp/ae_noexec.desktop");
    return utest_end();
}
