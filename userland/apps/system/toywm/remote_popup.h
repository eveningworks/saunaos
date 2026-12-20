#ifndef WM_REMOTE_POPUP_H
#define WM_REMOTE_POPUP_H

// The taskbar's remote-desktop item: shown while somebody is connected (lit
// in the accent while one sees the desktop), from the kernel's record of
// what remote sessions did (QUERY_REMOTELOG) and the sessions open now
// (net/uremote.h). The CARD -- the sessions with their buttons, the records
// -- is the desktop shell's (wm_cards.h).

#define REMOTE_ROWS 10

void remote_tray_init(void);
void remote_poll(void);            // once a second
int  remote_tray_hidden(void);
int  remote_tray_id(void);
int  remote_session_count(void);
void remote_peer(char *out, unsigned cap);
int  remote_row_count(void);
void remote_row_text(int i, char *out, unsigned cap);
int  remote_live_count(void);
int  remote_desktop_live(void);    // the icon is lit

#endif // WM_REMOTE_POPUP_H
