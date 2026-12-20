// See base/uactivation.h.
#include "base/uactivation.h"
#include "base/uwmchan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASK_TIMEOUT_MS 1000

_Static_assert(WIN_ACTIVATION_TOKEN_LEN <= WIN_TITLE_LEN, "a token rides the text field");

int uactivation_export(struct uchan_client *c) {
    struct uchan_client own;
    if (!c && uchan_client_open(&own, WMCHAN_SERVICE) != 0) return 0;
    struct wmchan_msg m, r;
    memset(&m, 0, sizeof m);
    memset(&r, 0, sizeof r);
    m.type = WIN_REQ_ACTIVATION_TOKEN;
    int ok = uchan_call(c ? c : &own, &m, sizeof m, &r, sizeof r, ASK_TIMEOUT_MS) == 0 && r.a == 1;
    if (!c) uchan_client_close(&own);
    if (!ok) return 0;
    r.text[WIN_ACTIVATION_TOKEN_LEN - 1] = '\0';
    return setenv(UACTIVATION_ENV, r.text, 1) == 0;
}

void uactivation_redeem(struct uchan_client *c) {
    const char *t = getenv(UACTIVATION_ENV);
    if (!t) return;
    struct wmchan_msg m;
    memset(&m, 0, sizeof m);
    m.type = WIN_REQ_ACTIVATION_REDEEM;
    snprintf(m.text, sizeof m.text, "%s", t);
    uchan_send(c, &m, sizeof m);   // a fresh ring is empty
    unsetenv(UACTIVATION_ENV);     // `t` is dead from here
}
