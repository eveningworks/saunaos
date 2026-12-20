#ifndef NETWORK_POPUP_H
#define NETWORK_POPUP_H

#include <stdint.h>
#include "net/unetview.h"

// The taskbar's network item: a state-shaped icon left of the speaker. Its
// CARD is the desktop shell's (wm_cards.h); the icon, what the sign-in
// screen says about the network, and `gui network`'s facts are here, read
// through net/unetview.h as the card reads them.
//
// THREE STATES, AND THE MIDDLE ONE IS THE HONEST PART: the icon says
// "connected" only on the evidence of an ADDRESS, never on a link flag a
// driver may not have (QEMU's e1000 has none), and an address held while
// netd is still asking is not a connection.

// Registers the tray item. Once, from wm.c's startup.
void network_tray_init(void);
// Re-reads the card and updates the icon and the item's visibility: once a
// second, a cadence (there is no netdev generation in the ABI).
void network_poll(void);

void network_view(struct unetview *v);
int  network_tray_hidden(void);
int  network_tray_id(void);
// The state in a word, then how -- the sign-in screen's card, which must not
// say it differently from the tray's card; the badge's colour in *badge.
void network_headline(char *title, unsigned tcap, char *sub, unsigned scap, uint32_t *badge);
// The icon now, its connecting frames included.
const char *network_icon(void);

#endif
