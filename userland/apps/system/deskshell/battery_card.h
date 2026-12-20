#ifndef BATTERY_CARD_H
#define BATTERY_CARD_H

// The battery card: the charge and what it is doing in the header, a charge
// bar (the icon's own amber or red when low), the details, and Power
// settings. Read from base/upower.h, as the compositor's tray item is; the
// low notice and the icon are the compositor's (toywm's battery_popup.c).

struct battery_geom {
    int x, y, w, h;                    // the card
    int tray_x, tray_y, tray_w, tray_h;
    int pad, hero_h, row_h;
    int bar_x, bar_y, bar_w, bar_h;    // the charge bar under the header
    int rule_y;
    int cap_y, kv_y, kv_rows, kv_key_w;
    int foot_y, foot_h, btn_y, btn_h;
    int set_x, set_w;                  // "Power settings..."
};

extern int battery_open;

void battery_card_init(void);
void battery_poll(void);              // while a card is up
int  battery_present(void);           // a battery is in: Quick Settings' header shows it
void battery_summary(char *out, unsigned cap);
const char *battery_icon(void);       // the icon now, for the header

void battery_geometry(struct battery_geom *g);
void battery_draw(int mx, int my);
int  battery_handle_click(int mx, int my);
int  battery_hover_at(int mx, int my);
void battery_damage(void);
int  battery_rect(int *x, int *y, int *w, int *h);
void battery_close(void);
void battery_open_page(void);         // Quick Settings' Battery page, or the card

#endif
