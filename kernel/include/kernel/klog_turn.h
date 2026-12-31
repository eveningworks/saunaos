#ifndef KERNEL_KLOG_TURN_H
#define KERNEL_KLOG_TURN_H

// The kernel log's one-writer-at-a-time turn (klog.c), for its KTEST:
// every other caller writes through klog.h, which takes it.
#include <stdint.h>

int64_t klog_turn_take(void);        // the turn, or -1: none taken (this core writes already, or panics)
void klog_turn_give(int64_t turn);

#endif
