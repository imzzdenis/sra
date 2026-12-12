/* sramain.c — Linux console entry point
   Compile: see SRA/src/Makefile */

#include <termios.h>
#include <signal.h>
#include <sys/select.h>
#include "sra_types.h"
#include "midi_device.h"
#include "sra_ui.h"
#include "sra_engine.h"
#include "sra_config.h"

/* ---- module-level singletons ---- */

static MidiDevice g_midi;
static AppUI      g_ui;
static AppState   g_app = { 0, 0, 0, 60 };
static SraEngine  g_engine;

/* ---- terminal raw-mode helpers ---- */

static struct termios        g_orig_termios;
static int                   g_has_tty     = 0;
static volatile sig_atomic_t g_quit_signal = 0;

static void restore_terminal(void) {
    if (g_has_tty) {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_orig_termios);
        printf("\n");
    }
}

static void set_raw_mode(void) {
    struct termios raw = g_orig_termios;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw.c_cc[VMIN]  = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
}

/* ---- signal handler (Ctrl+C / SIGTERM) ---- */

static void handle_quit_signal(int sig) {
    (void)sig;
    g_quit_signal = 1;
}

static int start_sra_engine(void) {
    int err = midi_device_open(&g_midi, NULL);
    if (err) {
        restore_terminal();
        fprintf(stderr, "MIDI open error %d (IN=888, OUT=999)\n", err);
        engine_destroy(&g_engine);
        return 1;
    }
    if (g_has_tty) {
        /* Restore terminal and print banner BEFORE starting engine,
           so the chord line always appears after "Running." and
           ui_notify_chord's \r keeps updating the same line. */
        tcsetattr(STDIN_FILENO, TCSANOW, &g_orig_termios);
        printf("\n\nRunning. Press Ctrl+C to quit.\n");
        fflush(stdout);
    }
    /* A style-file failure is reported by cb_error; the return
       value tells us startup could not complete. */
    err = engine_start(&g_engine,
                       g_app.melody_channel,
                       12 * g_app.ctrl_offset,
                       g_app.split_point);
    if (err) {
        fprintf(stderr, "\nSRA startup failed: Error(%d)\n", err);
        engine_destroy(&g_engine);
        return err;
    }
    g_app.status = 3;
    return 0;
}

/* ---- main ---- */

int main(void) {
    struct sigaction sa;
    int ch, rc, auto_start;

    g_has_tty = isatty(STDIN_FILENO);
    if (g_has_tty) {
        tcgetattr(STDIN_FILENO, &g_orig_termios);
        atexit(restore_terminal);
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_quit_signal;
    sigaction(SIGINT,  &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    midi_device_probe(&g_midi);
    ui_init(&g_ui);
    engine_init(&g_engine, &g_midi, NULL);

    auto_start = sra_load_ini("sra.ini", &g_midi, &g_app);
    if (auto_start && !g_has_tty) {
        printf("SRA headless: IN=%s (%s) OUT=%s (%s) CTRL=%s CH=%d OFFSET=%d SPLIT=%d\n",
               g_midi.in_ports[g_midi.in_index].addr,
               g_midi.in_ports[g_midi.in_index].name,
               g_midi.out_ports[g_midi.out_index].addr,
               g_midi.out_ports[g_midi.out_index].name,
               (g_midi.ctrl_index >= 0)
                   ? g_midi.in_ports[g_midi.ctrl_index].addr : "none",
               g_app.melody_channel + 1,
               g_app.ctrl_offset,
               g_app.split_point);
        fflush(stdout);
        rc = start_sra_engine();
        if (rc != 0) return rc;
    } else if (auto_start && g_has_tty) {
        fd_set rfds;
        struct timeval tv;
        int sel;

        g_app.status = 2;
        ui_print_state(&g_ui, &g_midi, &g_app);
        printf("  Auto-starting in 2s... (Press any key to change setup)\n");
        fflush(stdout);

        set_raw_mode();
        FD_ZERO(&rfds);
        FD_SET(STDIN_FILENO, &rfds);
        tv.tv_sec  = 2;
        tv.tv_usec = 0;
        sel = select(STDIN_FILENO + 1, &rfds, NULL, NULL, &tv);
        if (g_quit_signal) {
            engine_destroy(&g_engine);
            return 0;
        }
        if (sel > 0) {
            /* Key pressed: consume it and enter interactive setup. */
            (void)getchar();
            g_app.status = 1;
        } else {
            rc = start_sra_engine();
            if (rc != 0) return rc;
        }
    } else {
        if (!g_has_tty) {
            fprintf(stderr,
                    "SRA: headless mode requires midi_in and midi_out in sra.ini\n");
            engine_destroy(&g_engine);
            return 1;
        }
        if (g_midi.in_count > 0 && g_midi.out_count > 0)
            g_app.status = 1;
        set_raw_mode();
    }

    if (g_app.status == 1) {
        /* ---- setup phase: raw keypresses drive device / channel selection ---- */
        ui_print_state(&g_ui, &g_midi, &g_app);

        while (g_app.status == 1 && !g_quit_signal) {
            int act;
            ch = getchar();
            if (ch == EOF || ch == 3 /* Ctrl+C */) break;

            act = ui_on_keydown(&g_ui, &g_midi, (unsigned int)ch, &g_app);
            if (act) {
                if (act == 2)
                    sra_save_ini("sra.ini", &g_midi, &g_app);
                rc = start_sra_engine();
                if (rc != 0) return rc;
            }
        }
    }

    if (g_app.status != 3) {
        engine_destroy(&g_engine);
        return 0;
    }

    /* ---- running phase: wait for Ctrl+C / SIGTERM ---- */
    while (!g_quit_signal)
        pause();

    engine_destroy(&g_engine);
    return 0;
}
