#ifndef DRIVES_CARD_H
#define DRIVES_CARD_H

// The drives card: each stick plugged in, with its volumes under it when it
// has several, each disc image mounted as a CD drive, Open and Eject on each
// row (ui/uui_drive.h), Eject all and Disks. Ejecting is automountd's
// (base/udrive.h); a refusal is a notice. The tray's item is drawn from this
// list (tray.c); the compositor opens this card itself when a stick plugged
// in while the desktop runs is mounted -- and a card that opened itself
// closes again here, when it is left alone.

struct drives_geom {
    int x, y, w, h;                  // the card
    int tray_x, tray_y, tray_w, tray_h;
    int pad, hero_h;
    int list_y, list_h;              // the rows (ui/uui_drive.h)
    int foot_y, foot_h, btn_y, btn_h;
    int all_x, all_w;                // Eject all
    int gear_x, gear_w;              // Disks
};

extern int drives_open;

void drives_card_init(void);
void drives_poll(void);
void drives_open_card(void);         // as cards_itself() says it was asked for
void drives_geometry(struct drives_geom *g);
void drives_draw(int mx, int my);
int  drives_handle_click(int mx, int my);
int  drives_hover_at(int mx, int my);
void drives_damage(void);
int  drives_rect(int *x, int *y, int *w, int *h);
void drives_close(void);

int  drives_count(void);
int  drives_present(void);       // a stick or a disc image is in: the tray shows its item
const char *drives_row_title(int i);
const char *drives_row_sub(int i);
const char *drives_row_point(int i);
int  drives_row_busy(int i);
int  drives_row_indent(int i);   // a volume under its stick's row
int  drives_row_image(int i);    // a disc image mounted as a CD drive
int  drives_disk_count(void);    // sticks, not volumes: the header's count
int  drives_button(int row, int btn, int r[4]);
int  drives_opened_itself(void);
// An eject asked and not answered yet; read automountd's answers.
int  drives_waiting(void);
void drives_replies(void);

#endif
