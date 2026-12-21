#ifndef NETWORK_POPUP_H
#define NETWORK_POPUP_H

#include <stdint.h>
#include "net/unetview.h"

// THE NETWORK'S STATE as toywm still needs it: what the sign-in screen says
// about the network, and `gui network`'s facts, read through net/unetview.h as
// the desktop shell's tray icon and card read them (deskshell's tray.c,
// network_card.c).
//
// THREE STATES, AND THE MIDDLE ONE IS THE HONEST PART: the icon says
// "connected" only on the evidence of an ADDRESS, never on a link flag a
// driver may not have (QEMU's e1000 has none), and an address held while
// netd is still asking is not a connection.

// Reads the state again: once a second, a cadence (there is no netdev
// generation in the ABI).
void network_poll(void);

void network_view(struct unetview *v);
int  network_tray_hidden(void);   // the shell drew no item for it (wm_tray.h)
// The state in a word, then how -- the sign-in screen's card, which must not
// say it differently from the tray's card; the badge's colour in *badge.
void network_headline(char *title, unsigned tcap, char *sub, unsigned scap, uint32_t *badge);
// The icon for the sign-in screen: the still one while it connects.
const char *network_icon(void);

#endif
