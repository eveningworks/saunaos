#ifndef UUI_ORDERLIST_H
#define UUI_ORDERLIST_H

// uui_orderlist -- ROWS WHOSE ORDER IS THE PERSON'S: a grip, a label and up
// to a few colour swatches, one row current. A row dragged goes where the
// line shows; Alt+Up and Alt+Down move the current one, Del asks for it to
// be taken out -- the lists of GNOME's input sources and KDE's language
// page. The Theme Editor's layers; a rule list, a search order.
//
// THE ROWS ARE THE CALLER'S, the first drawn at the top. The list changes
// nothing itself: what was asked for waits in uui_orderlist_take(), and the
// caller changes its own data, the rows and `current`.
//
// Not ui/uui_layerlist.h, which is a PICTURE's layers: a thumbnail, an eye
// and an opacity on each, bottom first.

#include <stdint.h>
#include "ui/uui_sbar.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UUI_ORDERLIST_SWATCHES 5

struct uui_orderrow {
    const char *label;                          // not owned
    int nswatch;
    uint32_t swatch[UUI_ORDERLIST_SWATCHES];    // 0xRRGGBB, at the row's right
};

enum uui_order_event {
    UUI_ORDER_NONE,
    UUI_ORDER_PICK,      // `row` is to be current
    UUI_ORDER_MOVE,      // `row` is to stand at index `to`
    UUI_ORDER_REMOVE,    // Del on `row`
};

struct uui_orderlist {
    int x, y, w, h;
    const struct uui_orderrow *rows;   // the caller's
    int count;
    int current;                       // the caller's: -1 none
    const char *empty;                 // said while there is no row, or NULL
    int show_rows;                     // how many rows its natural height has room for
    // --- OWNED --------------------------------------------------------
    uint8_t well;                      // the theme's frame round that rect (uui_well_take())
    struct uui_sbar sb;
    int top, hot, focused;
    int press, press_y, dragging, drop_at;   // a drag: its row, where it began, under way, the gap it would go in
    enum uui_order_event ev;
    int ev_row, ev_to;
};

void uui_orderlist_init(struct uui_orderlist *l);
int  uui_orderlist_row_h(void);
// What was last asked for, once. UUI_ORDER_NONE when nothing was.
enum uui_order_event uui_orderlist_take(struct uui_orderlist *l, int *row, int *to);
// Scrolls so that `row` can be seen.
void uui_orderlist_show(struct uui_orderlist *l, int row);

extern const struct uui_widget_ops uui_orderlist_ops;

#ifdef __cplusplus
}
#endif

#endif
