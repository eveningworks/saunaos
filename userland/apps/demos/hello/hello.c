// Hello -- the smallest GUI app, docs/guides/gui-app-tutorial.md's first
// one: change the two together. It names no size, ground or colour on
// purpose; tools/hostchecks/uitest/hello_app_uitest.c holds uapp to them.
#include "ui/uapp.h"

static void draw(struct uapp *a, struct uapp_draw *d) {
    (void)a;
    uapp_text(d, 20, 20, "Hello, SaunaOS!");
}

int main(void) {
    return uapp_run(&(struct uapp_desc){ .title = "Hello", .on_draw = draw });
}
