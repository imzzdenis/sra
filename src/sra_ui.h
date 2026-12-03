#ifndef SRA_UI_H
#define SRA_UI_H

#include "sra_types.h"
#include "midi_device.h"
#include "libsracore/sracore.h"

/* ------------------------------------------------------------------ */
/* App-level state (shared by both platforms)                           */
/* ------------------------------------------------------------------ */

typedef struct {
    int status;          /* 0=no device  1=setup  3=running */
    int melody_channel;  /* 0-15, displayed as 1-16         */
    int ctrl_offset;     /* -1, 0, or +1                    */
} AppState;

/* ------------------------------------------------------------------ */
/* UI context (platform-specific fields)                                */
/* ------------------------------------------------------------------ */

#ifdef _WIN32
typedef struct {
    HWND hwnd;
    char text_buf[80];
} AppUI;
#else
typedef struct {
    char text_buf[80];
} AppUI;
#endif

/* ------------------------------------------------------------------ */
/* Melody channel selection                                             */
/* ------------------------------------------------------------------ */
/* The keyboard's own transmit channel must not collide with one the
   arranger itself drives, otherwise the style's own notes and the
   player's melody end up on the same channel and sra_reset() sends that
   channel two different volume/reverb settings.  The engine uses,
   1-based, channels 2, 3, 5, 6, 7, 8, 9, 10, 11, 12 and 13 - so the
   setup screen offers only MIDI channel 1 and 4, the two free ones
   below the accompaniment range.  (14-16 are free too, but out of the
   range a 49/61-key instrument normally transmits on.) */

/* Step through the allowed melody channels.  cur/return are 0-based;
   delta is +1 or -1.  A value that is not in the list steps as if it
   were the first entry, so an out-of-range value cannot get stuck. */
static inline int ui_step_melody_channel(int cur, int delta) {
    static const int allowed[] = { 0, 3 };   /* 0-based: shown as 1 and 4 */
    const int n = (int)(sizeof(allowed) / sizeof(allowed[0]));
    int i, at = 0;
    for (i = 0; i < n; i++) if (allowed[i] == cur) { at = i; break; }
    at += (delta > 0) ? 1 : -1;
    if (at < 0)  at = 0;
    if (at >= n) at = n - 1;
    return allowed[at];
}

/* ------------------------------------------------------------------ */
/* Common API                                                           */
/* ------------------------------------------------------------------ */

/* Handle a keydown event during the setup phase (status == 1).
   key: VK code on Windows, raw char value on Linux.
   Returns 1 if the START key ('S') was pressed. */
int ui_on_keydown(AppUI *ui, MidiDevice *dev, unsigned int key,
                  AppState *app);

/* ------------------------------------------------------------------ */
/* Platform-specific API                                                */
/* ------------------------------------------------------------------ */

#ifdef _WIN32

/* Must be called once with the main window handle. */
void ui_init(AppUI *ui, HWND hwnd);

/* Paint the client area (called from WM_PAINT). */
void ui_paint(AppUI *ui, MidiDevice *dev, AppState *app,
              HDC hdc, SraCore *sra);

/* Force a window repaint (called by chord/tempo callbacks). */
void ui_refresh(AppUI *ui);

#else  /* Linux */

void ui_init(AppUI *ui);

/* Print current setup state to stdout (clears screen). */
void ui_print_state(AppUI *ui, MidiDevice *dev, AppState *app);

/* Reprint setup (called after each keypress). */
void ui_refresh(AppUI *ui);

/* Called by engine callbacks to display chord / time signature / tempo / beat updates. */
void ui_notify_status(const char *chord_name, int beats_per_bar, int note_value,
                      int bpm, const char *beat_str);

/* Called by the error callback.  Prints the code on its own line and
   redraws the chord line underneath, so a recoverable style-load
   failure stays visible without stopping the program. */
void ui_notify_error(int code);

#endif /* _WIN32 */

#endif /* SRA_UI_H */
