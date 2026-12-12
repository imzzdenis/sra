/* sra_ui_linux.c — Console-mode user interface (Linux) */

#include "sra_ui.h"
#include <termios.h>

/* Module-level state kept for ui_refresh / ui_notify_status */
static MidiDevice *g_dev            = NULL;
static AppState   *g_app            = NULL;
static char        g_chord[16]      = "-";
static int         g_beats_per_bar  = 4;
static int         g_note_value     = 4;
static int         g_bpm            = 0;
static char        g_beat_str[24]   = "";

/* ------------------------------------------------------------------ */
/* Init                                                                 */
/* ------------------------------------------------------------------ */

void ui_init(AppUI *ui) {
    (void)ui;
}

/* ------------------------------------------------------------------ */
/* Setup display                                                        */
/* ------------------------------------------------------------------ */

void ui_print_state(AppUI *ui, MidiDevice *dev, AppState *app) {
    (void)ui;
    g_dev = dev;
    g_app = app;

    /* ANSI: clear screen, cursor home */
    printf("\033[2J\033[H");
    printf("Software-based Real-time Arranger v4.26 by ZZ-Denis @ NazoMusic\n");
    printf("===============================================================\n\n");

    if (dev->in_count == 0 && dev->out_count == 0) {
        printf("  No ALSA rawmidi ports found.\n");
        printf("  Check that a MIDI interface is connected and\n");
        printf("  'snd_rawmidi' kernel module is loaded.\n\n");
    } else {
        int in_ok  = dev->in_count  > 0;
        int out_ok = dev->out_count > 0;

        printf("  [Q/Z] MIDI IN   [%d/%d]: %s\n",
               in_ok  ? dev->in_index  + 1 : 0, dev->in_count,
               in_ok  ? dev->in_ports [dev->in_index ].addr : "(none)");
        if (in_ok)
            printf("         %s\n",
                   dev->in_ports[dev->in_index].name);

        printf("  [E/C] MIDI OUT  [%d/%d]: %s\n",
               out_ok ? dev->out_index + 1 : 0, dev->out_count,
               out_ok ? dev->out_ports[dev->out_index].addr : "(none)");
        if (out_ok)
            printf("         %s\n",
                   dev->out_ports[dev->out_index].name);

        printf("  [W/X] Channel : %d   (only 1 or 4)\n", app->melody_channel + 1);
        printf("  [O]   Ctrl Offset: %d\n", app->ctrl_offset);
        printf("  [R/V] Split Key: %d\n", app->split_point);
        if (dev->ctrl_index >= 0 && dev->ctrl_index < dev->in_count)
            printf("  [T/B] MIDI CTRL [%d/%d]: %s (%s)\n\n",
                   dev->ctrl_index + 1, dev->in_count,
                   dev->in_ports[dev->ctrl_index].addr,
                   dev->in_ports[dev->ctrl_index].name);
        else
            printf("  [T/B] MIDI CTRL : none\n\n");

        if (app->status == 1) {
            if (in_ok && out_ok)
                printf("  [S] START   [F] SAVE & START\n");
            else
                printf("  (Need both IN and OUT devices to start)\n");
        }
    }
    fflush(stdout);
}

void ui_refresh(AppUI *ui) {
    if (g_dev && g_app) ui_print_state(ui, g_dev, g_app);
}

/* ------------------------------------------------------------------ */
/* Running phase: chord / time signature / tempo / beat display         */
/* ------------------------------------------------------------------ */

static void ui_print_status_line(void) {
    /* Order: Chord, TimeSig, Tempo, Current Beat (+4 trailing spaces before cursor) */
    printf("\r  Chord: %-14s  TimeSig: %d/%-2d  Tempo: %3d BPM  Beat: %s    \033[K",
           g_chord, g_beats_per_bar, g_note_value, g_bpm, g_beat_str);
    fflush(stdout);
}

void ui_notify_error(int code) {
    /* Leave the failed-load message on its own line, then redraw the
       status line so the \r updates keep working below it. */
    printf("\r  Error(%d)%-30s\n", code, "");
    ui_print_status_line();
}

void ui_notify_status(const char *chord_name, int beats_per_bar, int note_value,
                      int bpm, const char *beat_str) {
    strncpy(g_chord, chord_name ? chord_name : "-", sizeof(g_chord) - 1);
    g_chord[sizeof(g_chord) - 1] = '\0';
    g_beats_per_bar = beats_per_bar;
    g_note_value    = note_value;
    g_bpm           = bpm;
    strncpy(g_beat_str, beat_str ? beat_str : "", sizeof(g_beat_str) - 1);
    g_beat_str[sizeof(g_beat_str) - 1] = '\0';
    ui_print_status_line();
}

/* ------------------------------------------------------------------ */
/* Keyboard handling (setup phase)                                      */
/* ------------------------------------------------------------------ */

int ui_on_keydown(AppUI *ui, MidiDevice *dev, unsigned int ch,
                  AppState *app) {
    int start = 0;

    switch (ch | 0x20u) { /* fold to lowercase */
    case 'q': midi_device_select_in (dev, +1); break;
    case 'z': midi_device_select_in (dev, -1); break;
    case 'e': midi_device_select_out(dev, +1); break;
    case 'c': midi_device_select_out(dev, -1); break;
    case 'w': app->melody_channel = ui_step_melody_channel(app->melody_channel, +1); break;
    case 'x': app->melody_channel = ui_step_melody_channel(app->melody_channel, -1); break;
    case 'o':
        app->ctrl_offset++;
        if (app->ctrl_offset == 3) app->ctrl_offset = -2;
        break;
    case 'r': if (app->split_point < 127) app->split_point++; break;
    case 'v': if (app->split_point > 1)   app->split_point--; break;
    case 't': midi_device_select_ctrl(dev, +1); break;
    case 'b': midi_device_select_ctrl(dev, -1); break;
    case 's': start = 1; break;
    case 'f': start = 2; break;
    }

    if (!start) ui_refresh(ui);
    return start;
}
