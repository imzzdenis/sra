/* sra_ui_win.c — Win32 GDI user interface */

#include "sra_ui.h"

static AppUI *g_ui = NULL; /* for ui_refresh from any context */

void ui_init(AppUI *ui, HWND hwnd) {
    ui->hwnd = hwnd;
    g_ui     = ui;
}

void ui_refresh(AppUI *ui) {
    InvalidateRect(ui->hwnd, NULL, TRUE);
    UpdateWindow(ui->hwnd);
}

/* ------------------------------------------------------------------ */
/* Painting helpers                                                     */
/* ------------------------------------------------------------------ */

static void paint_str(AppUI *ui, HDC hdc, int x, int y,
                      const char *s) {
    strncpy(ui->text_buf, s, sizeof(ui->text_buf) - 1);
    ui->text_buf[sizeof(ui->text_buf) - 1] = '\0';
    TextOut(hdc, x, y, ui->text_buf, lstrlen(ui->text_buf));
}

static void paint_int(AppUI *ui, HDC hdc, int x, int y, int value) {
    sprintf(ui->text_buf, "%d", value);
    TextOut(hdc, x, y, ui->text_buf, lstrlen(ui->text_buf));
}

static void paint_setup_rows(AppUI *ui, MidiDevice *dev, AppState *app,
                              HDC hdc) {
    TextOut(hdc, 10, 10, "[Q][Z] MIDI IN:", 15);
    paint_str(ui, hdc, 160, 10, dev->in_caps.szPname);

    TextOut(hdc, 10, 30, "[E][C] MIDI OUT:", 16);
    paint_str(ui, hdc, 160, 30, dev->out_caps.szPname);

    TextOut(hdc, 10, 50, "[W][X] Channel (1 or 4):", 24);
    paint_int(ui, hdc, 160, 50, app->melody_channel + 1);

    TextOut(hdc, 10, 70, "[O] Ctrl Offset:", 16);
    paint_int(ui, hdc, 160, 70, app->ctrl_offset);

    TextOut(hdc, 10, 90, "[R][V] Split Key:", 17);
    paint_int(ui, hdc, 160, 90, app->split_point);

    TextOut(hdc, 10, 110, "[T][B] MIDI CTRL:", 17);
    paint_str(ui, hdc, 160, 110,
              (dev->ctrl_index >= 0) ? dev->ctrl_caps.szPname : "none");
}

void ui_paint(AppUI *ui, MidiDevice *dev, AppState *app,
              HDC hdc, SraCore *sra) {
    if (app->status == 1) {
        paint_setup_rows(ui, dev, app, hdc);
        TextOut(hdc, 10, 130, "[S] START   [F] SAVE & START", 28);
    } else if (app->status == 2) {
        paint_setup_rows(ui, dev, app, hdc);
        TextOut(hdc, 10, 130,
                "Auto-starting in 2s... (Press any key to change setup)", 54);
    } else if (app->status >= 3) {
        char ts_buf[16];
        paint_setup_rows(ui, dev, app, hdc);

        TextOut(hdc, 10, 130, "Chord:", 6);
        paint_str(ui, hdc, 160, 130, sracore_chord_name(sra));

        sprintf(ts_buf, "%d/%d",
                (int)sracore_beats_per_bar(sra),
                (int)sracore_note_value(sra));
        TextOut(hdc, 10, 150, "Time Sig:", 9);
        paint_str(ui, hdc, 160, 150, ts_buf);

        TextOut(hdc, 10, 170, "Tempo:", 6);
        paint_int(ui, hdc, 160, 170, (int)sracore_tempo(sra));

        TextOut(hdc, 10, 190, "Beat:", 5);
        paint_str(ui, hdc, 160, 190, sracore_beat_str(sra));
    }
}

/* ------------------------------------------------------------------ */
/* Keyboard handling (setup phase)                                      */
/* ------------------------------------------------------------------ */

int ui_on_keydown(AppUI *ui, MidiDevice *dev, unsigned int vkey,
                  AppState *app) {
    int start = 0;

    switch (vkey) {
    case 'Z': midi_device_select_in (dev, -1); break;
    case 'Q': midi_device_select_in (dev, +1); break;
    case 'C': midi_device_select_out(dev, -1); break;
    case 'E': midi_device_select_out(dev, +1); break;

    case 'X': app->melody_channel = ui_step_melody_channel(app->melody_channel, -1); break;
    case 'W': app->melody_channel = ui_step_melody_channel(app->melody_channel, +1); break;

    case 'O':
        app->ctrl_offset++;
        if (app->ctrl_offset == 3) app->ctrl_offset = -2;
        break;

    case 'V': if (app->split_point > 1)   app->split_point--; break;
    case 'R': if (app->split_point < 127) app->split_point++; break;
    case 'B': midi_device_select_ctrl(dev, -1); break;
    case 'T': midi_device_select_ctrl(dev, +1); break;

    case 'S': start = 1; break;
    case 'F': start = 2; break;
    }

    if (!start) ui_refresh(ui);
    return start;
}
