// Injected input: a remote desktop's keyboard and pointer, entering the
// input core where a device's would (SYS_INPUT_INJECT).
//
// driver-none: the input core's injection half, not a device
//
// Linux's uinput shape rather than the compositor's: a key goes through
// keyboard_key_event() like any keyboard's, so the layout, Caps Lock,
// dead keys, the Ctrl encoding, the by-position stream and the key tap
// all treat it as typed. Injecting above the kernel would have needed a
// second copy of that translation, and two encoders drift.
//
// **ONLY /bin/remoted MAY INJECT.** There is no privilege model to ask,
// so the gate is the caller's spawn path -- the identity rule the
// compositor already uses for screensavers and app grouping.
//
// **WHAT AN INJECTOR HOLDS IS ITS OWN, AND IS RELEASED WHEN IT EXITS**
// (input_inject_process_exit()): a server that crashed mid-chord would
// otherwise leave Shift down for the whole machine. Each viewer is a
// process, so each has a record here, as each uinput device has its own
// key state: one viewer leaving must not let go of the Ctrl another is
// holding. A key or a button is up once NO injector holds it. Buttons sit
// in their own mask beside the devices' (mouse_inject_buttons()), so a
// local mouse moving does not let go of a remote drag.
#include "input.h"
#include "keyboard.h"
#include "keyboard_layout.h"
#include "mouse.h"
#include "scheduler.h"
#include "syscalls.h"
#include "syscall_table.h"
#include "syscall_abi.h"   // struct input_inject, INPUT_INJECT_*
#include "vmm.h"
#include "errno.h"
#include "heap.h"
#include "irqflags.h"
#include "klog.h"
#include "string.h"
#include "ktest.h"

#define INJECT_PATH "/bin/remoted"
#define INJECT_KEYS 256   // every evdev keycode a layout can name (keyboard_layout.c)
#define KEY_WORDS (INJECT_KEYS / 32)

struct injector {
    struct injector *next;
    int pid;
    uint32_t held[KEY_WORDS];   // keycodes it pressed
    uint8_t buttons;            // and buttons, INPUT_INJECT_POINTER's mask
};
static struct injector *g_injectors;   // the syscall's and an exit's, both under the kernel lock

static int held(const struct injector *who, uint16_t kc) {
    return (who->held[kc / 32] & (1u << (kc % 32))) != 0;
}

static void key(struct injector *who, uint16_t kc, int down) {
    if (!kc || kc >= INJECT_KEYS) return;
    uint32_t bit = 1u << (kc % 32);
    if (down) who->held[kc / 32] |= bit;
    else      who->held[kc / 32] &= ~bit;
    if (!down)
        for (const struct injector *o = g_injectors; o; o = o->next)
            if (held(o, kc)) return;   // another viewer still has it down
    input_report_key(kc, down);
}

static void buttons(struct injector *who, uint8_t mask) {
    who->buttons = mask;
    for (const struct injector *o = g_injectors; o; o = o->next) mask |= o->buttons;
    mouse_inject_buttons(mask);
}

// Types `ch` on the active layout: its key, with Shift and AltGr pressed
// or let go around it as the level needs -- x11vnc's approach, since a
// VNC viewer sends the character, already shifted, and not the key.
static int inject_char(struct injector *who, int ch, int down) {
    uint16_t kc;
    int sh, ag;
    if (!keyboard_layout_find(ch, &kc, &sh, &ag)) return -ENOENT;
    if (!down) { key(who, kc, 0); return 0; }
    uint8_t mods = keyboard_mods_now();
    int has_sh = (mods & KEY_MOD_SHIFT) != 0, has_ag = (mods & KEY_MOD_ALTGR) != 0;
    // Past key(): put back at once, so nobody's to hold.
    if (sh != has_sh) input_report_key(INPUT_KEY_LEFTSHIFT, sh);
    if (ag != has_ag) input_report_key(INPUT_KEY_RIGHTALT, ag);
    key(who, kc, 1);
    if (ag != has_ag) input_report_key(INPUT_KEY_RIGHTALT, has_ag);
    if (sh != has_sh) input_report_key(INPUT_KEY_LEFTSHIFT, has_sh);
    return 0;
}

static void release_all(struct injector *who) {
    for (uint16_t kc = 1; kc < INJECT_KEYS; kc++)
        if (held(who, kc)) key(who, kc, 0);
    buttons(who, 0);
}

// `pid`'s record, made at its first event; NULL when out of memory.
static struct injector *injector_of(int pid) {
    for (struct injector *o = g_injectors; o; o = o->next)
        if (o->pid == pid) return o;
    struct injector *who = kmalloc(sizeof *who);
    if (!who) return 0;
    k_memset(who, 0, sizeof *who);
    who->pid = pid;
    uint64_t f = irq_save();
    who->next = g_injectors;
    g_injectors = who;
    irq_restore(f);
    return who;
}

void input_inject_process_exit(int pid) {
    uint64_t f = irq_save();
    struct injector **at = &g_injectors;
    while (*at && (*at)->pid != pid) at = &(*at)->next;
    struct injector *who = *at;
    if (who) {
        release_all(who);
        *at = who->next;
    }
    irq_restore(f);
    if (who) kfree(who);
}

static int inject_one(struct injector *who, const struct input_inject *e) {
    switch (e->op) {
    case INPUT_INJECT_KEY:
        key(who, e->code, e->x != 0);
        return 0;
    case INPUT_INJECT_CHAR:
        return inject_char(who, e->code, e->x != 0);
    case INPUT_INJECT_SCANCODE: {
        uint16_t kc;
        if (!keyboard_wire_keycode((uint8_t)e->code, (e->code & INPUT_INJECT_E0) != 0, &kc))
            return -ENOENT;
        key(who, kc, e->x != 0);
        return 0;
    }
    case INPUT_INJECT_POINTER:
        mouse_set_position(e->x, e->y);
        buttons(who, (uint8_t)e->code);
        return 0;
    case INPUT_INJECT_WHEEL:
        input_report_wheel(e->x);
        return 0;
    case INPUT_INJECT_RELEASE:
        release_all(who);
        return 0;
    default:
        return -EINVAL;
    }
}

int sys_input_inject(struct syscall_ctx *c) {
    int pid = scheduler_current_pid();
    char path[64];
    if (!scheduler_exec_path(pid, path, sizeof path) || k_strcmp(path, INJECT_PATH) != 0) {
        c->regs[14] = (uint64_t)(int64_t)-EPERM;
        return 0;
    }
    uint64_t n = c->a1;
    if (n == 0 || n > INPUT_INJECT_BATCH) {
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }
    struct input_inject ev[INPUT_INJECT_BATCH];
    if (!vmm_copy_from_user(c->pml4, ev, c->a0, n * sizeof ev[0])) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    struct injector *who = injector_of(pid);
    if (!who) {
        c->regs[14] = (uint64_t)(int64_t)-ENOMEM;
        return 0;
    }
    int done = 0, rc = 0;
    for (uint64_t i = 0; i < n; i++) {
        // Interrupts off around each event: the same state the keyboard
        // and mouse interrupts write, and each event is a few stores.
        uint64_t f = irq_save();
        rc = inject_one(who, &ev[i]);
        irq_restore(f);
        if (rc == -EINVAL) break;
        done++;
    }
    c->regs[14] = (uint64_t)(int64_t)(rc == -EINVAL ? -EINVAL : done);
    return 0;
}

// --- KTESTs --------------------------------------------------------------

KTEST("input", "an injected character presses Shift around a shifted key, then lets it go") {
    char saved[KB_LAYOUT_NAME_MAX];
    k_strlcpy(saved, keyboard_layout_current(), sizeof saved);
    KTEST_ASSERT(keyboard_layout_load("us") == 1);
    uint8_t before = keyboard_mods_now();
    struct input_inject a = { INPUT_INJECT_CHAR, 'A', 1, 0 };
    struct input_inject b = { INPUT_INJECT_CHAR, 'A', 0, 0 };
    struct injector *who = injector_of(4242);
    KTEST_ASSERT(who != 0);
    uint64_t f = irq_save();
    int r1 = inject_one(who, &a);
    int r2 = inject_one(who, &b);
    irq_restore(f);
    uint8_t after = keyboard_mods_now();
    int still = 0;
    for (int i = 0; i < KEY_WORDS; i++) still |= who->held[i] != 0;
    input_inject_process_exit(4242);
    keyboard_layout_load(saved);
    KTEST_ASSERT_EQ(r1, 0);
    KTEST_ASSERT_EQ(r2, 0);
    KTEST_ASSERT_EQ(after & KEY_MOD_SHIFT, before & KEY_MOD_SHIFT);
    KTEST_ASSERT_EQ(still, 0);
}

KTEST("input", "a character the layout cannot type is refused, and nothing is pressed") {
    struct input_inject e = { INPUT_INJECT_CHAR, 0x100, 1, 0 };
    struct injector who = { 0 };
    KTEST_ASSERT_EQ(inject_one(&who, &e), -ENOENT);
    struct input_inject bad = { 99, 0, 0, 0 };
    KTEST_ASSERT_EQ(inject_one(&who, &bad), -EINVAL);
}

KTEST("input", "an injected button survives the real mouse reporting none, and is released at exit") {
    int x, y;
    uint8_t btn;
    mouse_get_state(&x, &y, &btn);
    struct injector *who = injector_of(4242);
    KTEST_ASSERT(who != 0);
    uint64_t f = irq_save();
    struct input_inject p = { INPUT_INJECT_POINTER, 0x1, x, y };
    inject_one(who, &p);
    mouse_feed_buttons(0);          // a device's report: nothing held
    int px, py;
    uint8_t during, after;
    mouse_get_state(&px, &py, &during);
    input_inject_process_exit(4242);
    mouse_get_state(&px, &py, &after);
    while (mouse_try_get_button_edge(0, 0, 0)) {}   // the test's own edges
    irq_restore(f);
    KTEST_ASSERT_EQ(during & 1, 1);
    KTEST_ASSERT_EQ(after & 1, 0);
    for (struct injector *o = g_injectors; o; o = o->next) KTEST_ASSERT(o->pid != 4242);
}

KTEST("input", "a viewer that leaves, or lets go, does not release what another holds") {
    int x, y;
    uint8_t btn;
    mouse_get_state(&x, &y, &btn);
    struct injector *a = injector_of(4242), *b = injector_of(4243);
    KTEST_ASSERT(a != 0 && b != 0);
    struct input_inject ctrl = { INPUT_INJECT_KEY, INPUT_KEY_LEFTCTRL, 1, 0 };
    struct input_inject press = { INPUT_INJECT_POINTER, 0x1, x, y };
    struct input_inject none = { INPUT_INJECT_POINTER, 0, x, y };
    struct input_inject rel = { INPUT_INJECT_RELEASE, 0, 0, 0 };
    int px, py;
    uint8_t mods[4], btns[4];
    uint64_t f = irq_save();
    inject_one(a, &ctrl);
    inject_one(b, &ctrl);
    inject_one(a, &press);
    inject_one(b, &none);
    mods[0] = keyboard_mods_now(); mouse_get_state(&px, &py, &btns[0]);
    inject_one(b, &rel);                 // B's session ends...
    mods[1] = keyboard_mods_now(); mouse_get_state(&px, &py, &btns[1]);
    input_inject_process_exit(4243);     // ...and its process
    mods[2] = keyboard_mods_now(); mouse_get_state(&px, &py, &btns[2]);
    input_inject_process_exit(4242);     // then A's, which lets go
    mods[3] = keyboard_mods_now(); mouse_get_state(&px, &py, &btns[3]);
    while (mouse_try_get_button_edge(0, 0, 0)) {}   // the test's own edges
    irq_restore(f);
    for (int i = 0; i < 3; i++) {
        KTEST_ASSERT(mods[i] & KEY_MOD_CTRL);
        KTEST_ASSERT_EQ(btns[i] & 1, 1);
    }
    KTEST_ASSERT_EQ(mods[3] & KEY_MOD_CTRL, 0);
    KTEST_ASSERT_EQ(btns[3] & 1, 0);
}
