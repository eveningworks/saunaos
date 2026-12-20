#ifndef NETWORK_CARD_H
#define NETWORK_CARD_H

#include <stdint.h>
#include "net/unetview.h"

// The network card: the adapter's state in the header with its switch, the
// traffic since the card opened, the details (address, gateway, DNS, lease,
// adapter, MAC), and Copy address, Renew, Details... and the gear. Read
// through net/unetview.h, as the compositor's tray icon is (toywm's
// network_popup.c), so the two cannot disagree; the switch and Renew are
// netd's (net/unetctl.h), answered "accepted" and seen in the next poll.

extern int network_open;

void network_card_init(void);
void network_poll(void);        // at the opening and once a second while it is up
int  network_wait_ms(void);     // the busy bar's next frame, -1 for none

void network_draw(int mx, int my);
int  network_handle_click(int mx, int my);
int  network_hover_at(int mx, int my);
void network_damage(void);
int  network_rect(int *x, int *y, int *w, int *h);
void network_close(void);
void network_open_page(void);   // Quick Settings' page, or the card

struct network_geom {
    int x, y, w, h;
    int tray_x, tray_y, tray_w, tray_h;
    int pad, row_h;
    int hero_h;
    int sw_x, sw_y, sw_w, sw_h;            // the adapter's switch; w 0 with no device
    int graph_x, graph_y, graph_w, graph_h; // traffic; h 0 when not shown
    int legend_y;
    int kv_y, kv_rows, kv_key_w;           // DETAILS
    int note_y;                            // the no-device sentence
    int rule1_y, cap1_y, rule2_y, cap2_y;
    int foot_y, foot_h, btn_y, btn_h;
    int copy_x, copy_w, renew_x, renew_w, details_x, details_w, gear_x, gear_w;
};
void network_geometry(struct network_geom *g);
void network_view(struct unetview *v);

// For Quick Settings' tile.
int  network_tile_on(void);
void network_toggle(void);
void network_summary(char *out, unsigned cap);
const char *network_icon(void);

#endif
