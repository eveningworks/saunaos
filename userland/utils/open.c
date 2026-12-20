// open -- start the program that Handles= a file's type, from the
// shell. The resolver is base/uopen.h (the File Manager's double-click
// goes through the same one); this program adds the management verbs
// for the user's override file, which is what makes ~/.config/mimeapps.conf
// editable without an editor.
#include "base/uopen.h"
#include "base/uactivation.h"
#include "base/uconf.h"
#include "net/unetmount.h"
#include "base/cmd.h"
#include <string.h>
#include <stdio.h>
#include <unistd.h>   // geteuid
#include <ctype.h>
#include <errno.h>

static void lower(char *s) {
    for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "-l") == 0) {
        // The document IS the listing: one ".ext=entry" per line, the
        // person's over the machine's.
        struct etc_config_buf doc;
        if (!uconf_load(UOPEN_CONF, &doc)) {
            printf("no overrides (%s/%s)\n", geteuid() == 0 ? "/etc" : "~/.config", UOPEN_CONF);
            return 0;
        }
        fwrite(doc.data, 1, doc.size, stdout);
        etc_config_buf_free(&doc);
        return 0;
    }

    if (argc == 4 && strcmp(argv[1], "-s") == 0) {
        char ext[16];
        snprintf(ext, sizeof ext, "%s", argv[2]);
        lower(ext);
        if (ext[0] != '.' || !ext[1]) {
            fprintf(stderr, "open: '%s' is not an extension (need '.ext')\n",
                    argv[2]);
            return 1;
        }
        // `-` clears: the resolver treats it as absent, so the
        // declaration takes over again. Written rather than deleted
        // because the config rewriter has no remove verb.
        if (!uconf_set(UOPEN_CONF, ext, argv[3])) {
            cmd_fail("open", UOPEN_CONF);
            return 1;
        }
        return 0;
    }

    if (argc != 2 || argv[1][0] == '-') {
        cmd_usage("open <path> | open -l | open -s .ext <entry|/path|->");
        return 1;
    }

    // A share address (smb://nas/media/x.jpg) opens what it names, the
    // share mounted for the session first if nothing has it (net/unetmount.h).
    const char *what = argv[1];
    char target[512];
    if (unetmount_is_address(what)) {
        int rc = unetmount_open_address(what, target, sizeof target);
        if (rc) {
            fprintf(stderr, "open: %s: %s\n", what, rc == -EINVAL ? "not a share address (//server/share)"
                    : "the share could not be mounted");
            return 1;
        }
        what = target;
    }
    uactivation_export(0);   // this exits before the app's window is up
    if (uopen_spawn(what) < 0) {
        fprintf(stderr, "open: nothing opens %s\n", what);
        return 1;
    }
    return 0; // spawned, not waited for -- see base/uopen.h
}
