// The diagnostic registry's refusal paths and its chunking.
//
// NARROW ON PURPOSE. The interesting end-to-end case -- a real provider
// answering a real command -- needs a scheduled process, and the live
// desktop is exactly that: `tools/tests/sweep/guictl_test.py` and every GUI tool
// drive it. What is checked here is the logic a ring-3 test cannot
// reach: an unclaimed name, a name somebody else holds, a TAKE with
// nothing pending, and a reply that spans chunks.
//
// **THESE RUN IN THE LIVE KERNEL**, so a desktop may hold the name
// `gui`. Every test below uses a name of its own and never touches that
// one.
#include "ktest.h"
#include "diag.h"
#include "string.h"
#include <stddef.h>

#define TEST_NAME "ktest-diag"
#define TEST_PID  9001            // not a real pid; the registry never
                                  // dereferences one, it only compares
#define OTHER_PID 9002

static void msg_init(struct diag_msg *m, uint32_t type, const char *name) {
    k_memset(m, 0, sizeof *m);
    m->type = type;
    if (name) k_strlcpy(m->name, name, DIAG_NAME_LEN);
}

// Leaves the registry as it was found, so a later test -- and the live
// desktop -- see nothing.
static void release(int pid) {
    static struct diag_msg m;
    msg_init(&m, DIAG_RELEASE, TEST_NAME);
    diag_request(pid, &m);
}

KTEST("diag", "a name can be claimed, and only by one process") {
    release(TEST_PID); release(OTHER_PID);

    static struct diag_msg m;
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 1);
    KTEST_ASSERT(diag_have_provider(TEST_NAME));

    // Idempotent for the SAME pid: a provider that re-claims on every
    // poll (wm_client.c does) must not be refused its own name.
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 1);

    // ...and refused to anyone else, or a second process could silently
    // take over answering for a service that is still running.
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(OTHER_PID, &m), 0);

    release(TEST_PID);
    KTEST_ASSERT(!diag_have_provider(TEST_NAME));
}

KTEST("diag", "a command for a name nobody holds is refused, not queued") {
    release(TEST_PID);
    static struct diag_msg m;
    msg_init(&m, DIAG_CMD, TEST_NAME);
    k_strlcpy(m.text, "anything", DIAG_CMD_LEN);
    // 0, not -1: "no such provider" is a refusal the console turns into
    // a sentence naming what IS registered, not a protocol error.
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 0);
    KTEST_ASSERT_EQ(m.len, 0u);
}

KTEST("diag", "TAKE with nothing pending answers 0, which is the normal case") {
    release(TEST_PID);
    static struct diag_msg m;
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 1);

    // A wake says only "look at your sources", so a provider asks this
    // on every one and usually gets nothing. Answering 0 must not read
    // as a failure.
    msg_init(&m, DIAG_TAKE, NULL);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 0);
    KTEST_ASSERT_EQ(m.len, 0u);

    release(TEST_PID);
}

KTEST("diag", "a dead provider drops its name") {
    release(TEST_PID);
    static struct diag_msg m;
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 1);
    KTEST_ASSERT(diag_have_provider(TEST_NAME));

    diag_provider_gone(TEST_PID);
    // Without this a restarted service could never re-claim its own
    // name, since the registry would still be holding it for a pid that
    // no longer exists.
    KTEST_ASSERT(!diag_have_provider(TEST_NAME));
}

KTEST("diag", "diag_list names the registered providers") {
    release(TEST_PID);
    char buf[128];
    int before = diag_list(buf, sizeof buf);

    static struct diag_msg m;
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 1);

    int after = diag_list(buf, sizeof buf);
    KTEST_ASSERT_EQ(after, before + 1);
    // The console prints this when a name is not found, so it has to
    // actually contain the names rather than just count them.
    KTEST_ASSERT(k_strstr(buf, TEST_NAME) != NULL);

    release(TEST_PID);
}

// Asks TEST_NAME `cmd` as OTHER_PID and, when `taken`, has it taken; then
// the asker gives up. What it was told stays in `m`.
static void ask_and_give_up(struct diag_msg *m, const char *cmd, int taken) {
    msg_init(m, DIAG_CMD, TEST_NAME);
    k_strlcpy(m->text, cmd, DIAG_CMD_LEN);
    diag_request(OTHER_PID, m);
    if (taken) {
        msg_init(m, DIAG_TAKE, NULL);
        diag_request(TEST_PID, m);
    }
    diag_test_expire();
    msg_init(m, DIAG_MORE, NULL);
    diag_request(OTHER_PID, m);
}

static void reply(struct diag_msg *m, const char *text, unsigned flags) {
    msg_init(m, DIAG_REPLY, NULL);
    k_strlcpy(m->text, text, sizeof m->text);
    m->len = (uint32_t)k_strlen(text);
    m->flags = flags;
    diag_request(TEST_PID, m);
}

KTEST("diag", "a command nobody took in time is dropped, and its asker told it was not run") {
    release(TEST_PID);
    static struct diag_msg m;
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 1);
    ask_and_give_up(&m, "one", 0);
    int told = k_strstr(m.text, "not run") != NULL && !(m.flags & DIAG_F_PENDING);
    msg_init(&m, DIAG_TAKE, NULL);
    int took = diag_request(TEST_PID, &m);
    release(TEST_PID);
    KTEST_ASSERT(told);
    KTEST_ASSERT_EQ(took, 0);
}

// A stalled provider answers after its asker gave up. Read as the NEXT
// command's answer, that reply also dropped the next command unrun -- the
// desktop then lost a key the test had been told was queued.
KTEST("diag", "a late answer is nobody's, and the next command still runs") {
    release(TEST_PID);
    static struct diag_msg m;
    msg_init(&m, DIAG_CLAIM, TEST_NAME);
    KTEST_ASSERT_EQ(diag_request(TEST_PID, &m), 1);
    ask_and_give_up(&m, "one", 1);
    int told = k_strstr(m.text, "did not answer") != NULL;

    msg_init(&m, DIAG_CMD, TEST_NAME);
    k_strlcpy(m.text, "two", DIAG_CMD_LEN);
    int asked = diag_request(OTHER_PID, &m);
    reply(&m, "answer to o", DIAG_F_MORE);   // two pieces, as a long one comes
    reply(&m, "ne", 0);
    msg_init(&m, DIAG_MORE, NULL);
    diag_request(OTHER_PID, &m);
    int waiting = (m.flags & DIAG_F_PENDING) != 0;
    msg_init(&m, DIAG_TAKE, NULL);
    int took = diag_request(TEST_PID, &m) == 1 && k_strcmp(m.text, "two") == 0;
    reply(&m, "answer to two", 0);
    msg_init(&m, DIAG_MORE, NULL);
    diag_request(OTHER_PID, &m);
    int right = k_strcmp(m.text, "answer to two") == 0;
    release(TEST_PID);

    KTEST_ASSERT(told);
    KTEST_ASSERT_EQ(asked, 1);
    KTEST_ASSERT(waiting);
    KTEST_ASSERT(took);
    KTEST_ASSERT(right);
}
