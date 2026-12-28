// The signal ABI's names that tosh uses, over the host's <signal.h>.
#ifndef TOSH_HOST_SIGNAL_ABI_H
#define TOSH_HOST_SIGNAL_ABI_H
#include <signal.h>
#define SIGNAL_MAX 31
#define SIGNAL_EXIT_BASE 128
#define SIGNAL_STOP_BASE 256
#define SIGNAL_IS_STOP(code) ((code) >= SIGNAL_STOP_BASE)
#define PGID_NEW (-1)
#define PGID_SELF 0
#endif
