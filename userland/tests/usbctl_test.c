// TWO PROGRAMS ASKING TWO USB DEVICES AT ONCE EACH GET THEIR OWN ANSWER.
//
// A control transfer's data passes through the kernel: the controller is
// shared, and so was the page it lands in. An answer copied out after the
// next request had begun was the next device's.
//
// So: a thread per device asks for its configuration descriptor over and
// over, and every answer must be the one it gave when asked alone. Reading
// a descriptor changes nothing in the device.
//
// IT TAKES DEVICES NO DRIVER HAS (a webcam, a Bluetooth chip); with `--hid`
// keyboards and mice too, which are given back at the end. Fewer than two
// with different descriptors is a skip, said aloud. Needs root, as a claim
// does. SPAWNED or over a shell: it has threads.
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "rt/sys.h"
#include "query_abi.h"
#include "syscall_abi.h"
#include "base/utest.h"

#define MAX_DEV 4
#define ASKS    3000

static struct dev {
    int slot, was_bound, wrong, failed, asked;
    unsigned want;            // bytes asked for
    int got;                  // ...and sent, when asked alone
    uint8_t ref[64];
} g_dev[MAX_DEV];
static int g_n;

static int ask(struct dev *d, uint8_t *buf) {
    uint8_t setup[8] = { 0x80, 6, 0x00, 0x02, 0, 0, (uint8_t)d->want, 0 };   // GET_DESCRIPTOR(CONFIGURATION)
    return sys_usb_control(d->slot, setup, buf, d->want, 1);
}

static void *asker(void *arg) {
    struct dev *d = arg;
    uint8_t buf[64];
    for (d->asked = 0; d->asked < ASKS && d->failed < 20; d->asked++) {
        memset(buf, 0xEE, sizeof buf);
        int n = ask(d, buf);
        if (n < 0) d->failed++;
        else if (n != d->got || memcmp(buf, d->ref, (size_t)n)) d->wrong++;
    }
    return 0;
}

int main(int argc, char **argv) {
    int hid = argc > 1 && !strcmp(argv[1], "--hid");
    utest_begin("usbctl_test", "two USB devices asked at once answer for themselves", UTEST_VERDICT_FILE);
    struct query_usb q;
    QUERY_FOREACH(QUERY_USB, q, i) {
        if (g_n == MAX_DEV || (q.bound && !(hid && q.if_class == 3)) || q.if_class == 9) continue;
        struct dev *d = &g_dev[g_n];
        d->slot = (int)q.slot;
        d->was_bound = (int)q.bound;
        d->want = 34;
        if (sys_usb_claim(d->slot) < 0) continue;
        d->got = ask(d, d->ref);
        int same = 0;
        for (int k = 0; k < g_n; k++) same |= !memcmp(g_dev[k].ref, d->ref, sizeof d->ref);
        if (d->got < 9 || same) { sys_usb_release(d->slot, d->was_bound ? USB_RELEASE_REBIND : 0); continue; }
        g_n++;
    }
    if (g_n < 2) {
        printf("usbctl_test: SKIP -- %d free USB device(s) that differ, two are needed\n", g_n);
    } else {
        pthread_t t[MAX_DEV];
        for (int i = 0; i < g_n; i++) pthread_create(&t[i], NULL, asker, &g_dev[i]);
        for (int i = 0; i < g_n; i++) pthread_join(t[i], NULL);
    }
    for (int i = 0; i < g_n; i++) {
        struct dev *d = &g_dev[i];
        sys_usb_release(d->slot, d->was_bound ? USB_RELEASE_REBIND : 0);
        if (g_n < 2) continue;
        utest_checkf(!d->failed, "device %d answered: %d of %d asks failed", d->slot, d->failed, d->asked);
        utest_checkf(!d->wrong, "device %d's answers were its own: %d of %d were not", d->slot, d->wrong, d->asked);
    }
    return utest_end();
}
