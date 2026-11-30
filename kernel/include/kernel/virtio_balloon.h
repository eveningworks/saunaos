#ifndef VIRTIO_BALLOON_H
#define VIRTIO_BALLOON_H

// virtio-balloon: the reporter behind page_report.h, and the guest's
// memory stats for the host. Nothing to call -- it registers itself at
// probe and starts its [vballoon] worker at INIT_THREADS.
#include <stdint.h>

int virtio_balloon_present(void);  // bound, and the host offered reporting
uint64_t virtio_balloon_stats_requests(void);  // times the host took the stats buffer back

#endif
