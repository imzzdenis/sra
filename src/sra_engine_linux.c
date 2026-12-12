/* sra_engine_linux.c — pthreads real-time engine + ALSA MIDI IN reader */

#include "sra_engine.h"
#include "sra_ui.h"
#include "midi_msg.h"

/* ------------------------------------------------------------------ */
/* libsracore callbacks                                                 */
/* ------------------------------------------------------------------ */

static void cb_timer(SraCore *sra, void *userdata) {
    struct timespec ts;
    (void)userdata;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    /* Wrap at 1000 s to stay within a long on 32-bit systems. */
    sracore_set_now_usec(sra,
        (long)((ts.tv_sec % 1000L) * 1000000L + ts.tv_nsec / 1000L));
}

static void cb_notify_ui(SraCore *sra) {
    ui_notify_status(sracore_chord_name(sra),
                     (int)sracore_beats_per_bar(sra),
                     (int)sracore_note_value(sra),
                     (int)sracore_tempo(sra),
                     sracore_beat_str(sra));
}

static void cb_chord(SraCore *sra, void *userdata) {
    (void)userdata;
    cb_notify_ui(sra);
}

static void cb_tempo(SraCore *sra, void *userdata) {
    (void)userdata;
    cb_notify_ui(sra);
}

static void cb_time_sig(SraCore *sra, void *userdata) {
    (void)userdata;
    cb_notify_ui(sra);
}

static void cb_beat(SraCore *sra, void *userdata) {
    (void)userdata;
    cb_notify_ui(sra);
}

/* Recoverable: libsracore has already rolled the previous style back
   and keeps playing, so only report the code.  A failure during
   startup is caught by engine_start()'s return value instead. */
static void cb_error(SraCore *sra, int code, void *userdata) {
    (void)sra; (void)userdata;
    ui_notify_error(code);
}

/* Function mode + Shift on the keyboard (or SRA_CMD_QUIT): flush any
   pending NoteOffs before terminating so nothing stays stuck sounding. */
static void cb_quit(SraCore *sra, void *userdata) {
    SraEngine *eng = (SraEngine *)userdata;
    (void)sra;
    if (eng) midi_out_flush(eng);
    exit(0);
}

/* ------------------------------------------------------------------ */
/* ALSA MIDI IN reader thread                                           */
/* ------------------------------------------------------------------ */

/* Accumulates raw MIDI bytes from `handle` into complete messages, then
   calls midi_ctrl_process (when is_ctrl) or midi_in_process under the
   engine mutex. */
static void midi_read_loop(SraEngine *eng, snd_rawmidi_t *handle, int is_ctrl) {
    unsigned char  b;
    unsigned char  msg[3];
    int            got      = 0;  /* bytes collected (msg[0]=status) */
    int            expected = 0;  /* total bytes for this message     */
    int            in_sysex = 0;

    while (snd_rawmidi_read(handle, &b, 1) == 1) {
        /* SysEx handling */
        if (b == 0xf0) { in_sysex = 1; got = 0; continue; }
        if (b == 0xf7) { in_sysex = 0; got = 0; continue; }
        if (in_sysex)  continue;

        if (b >= 0x80) { /* new status byte */
            unsigned char type = b & 0xf0;
            if (b >= 0xf8) continue; /* single-byte system real-time; skip */
            if (b >= 0xf0) { got = 0; continue; } /* other system; skip    */
            msg[0]   = b;
            got      = 1;
            expected = (type == 0xc0 || type == 0xd0) ? 2 : 3;
        } else { /* data byte */
            if (got == 0) continue; /* no status received yet */
            msg[got++] = b;
            if (got == expected) {
                SRABYTE d2 = (expected == 3) ? (SRABYTE)msg[2] : 0;
                pthread_mutex_lock(&eng->cs);
                if (is_ctrl)
                    midi_ctrl_process(eng, (SRABYTE)msg[0], (SRABYTE)msg[1], d2);
                else
                    midi_in_process(eng, (SRABYTE)msg[0], (SRABYTE)msg[1], d2);
                pthread_mutex_unlock(&eng->cs);
                got = 1; /* running status: keep msg[0], reset data count */
            }
        }
    }
}

static void *midi_in_thread_func(void *arg) {
    SraEngine *eng = (SraEngine *)arg;
    midi_read_loop(eng, eng->midi->h_in, 0);
    return NULL;
}

static void *midi_ctrl_thread_func(void *arg) {
    SraEngine *eng = (SraEngine *)arg;
    midi_read_loop(eng, eng->midi->h_ctrl, 1);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Real-time engine thread                                              */
/* ------------------------------------------------------------------ */

static void *engine_thread_func(void *arg) {
    SraEngine          *eng = (SraEngine *)arg;
    struct sched_param  sp;
    long                last_usec;

    /* Request FIFO real-time scheduling (requires CAP_SYS_NICE or rtkit). */
    sp.sched_priority = sched_get_priority_max(SCHED_FIFO);
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    while (!eng->stop_requested) {
        last_usec = sracore_get_now_usec(eng->sra);

        pthread_mutex_lock(&eng->cs);
        while (last_usec == sracore_get_now_usec(eng->sra))
            sracore_step(eng->sra);
        pthread_mutex_unlock(&eng->cs);

        /* Yield 1 ms when the engine is ahead of real time. */
        if (sracore_is_ahead(eng->sra)) usleep(1000);

        pthread_mutex_lock(&eng->cs);
        midi_out_flush(eng);
        pthread_mutex_unlock(&eng->cs);
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                            */
/* ------------------------------------------------------------------ */

void engine_init(SraEngine *eng, MidiDevice *midi, void *platform_ctx) {
    (void)platform_ctx;
    eng->midi = midi;
    eng->sra  = sracore_create();
    eng->stop_requested      = 0;
    eng->threads_started     = 0;
    eng->ctrl_thread_started = 0;
    if (!eng->sra) {
        fprintf(stderr, "SRA: out of memory\n");
        exit(1);
    }
    pthread_mutex_init(&eng->cs, NULL);
}

int engine_start(SraEngine *eng, int key_ch, int offset, int split_point) {
    SraCallbacks cb = {0};
    int err;

    cb.on_chord    = cb_chord;
    cb.on_tempo    = cb_tempo;
    cb.on_time_sig = cb_time_sig;
    cb.on_beat     = cb_beat;
    cb.on_error    = cb_error;
    cb.on_timer    = cb_timer;
    cb.on_quit     = cb_quit;
    cb.userdata    = eng;

    sracore_set_callbacks(eng->sra, &cb);
    sracore_set_channel(eng->sra, key_ch, offset);
    sracore_set_split_point(eng->sra, split_point);
    if ((err = sracore_init(eng->sra)) != 0)
        return err;   /* no threads started; caller reports and exits */
    if (!sracore_load_style(eng->sra, 0))
        return sracore_last_error(eng->sra) ? sracore_last_error(eng->sra) : 1;

    cb_notify_ui(eng->sra);

    pthread_create(&eng->engine_tid,   NULL, engine_thread_func, eng);
    pthread_create(&eng->midi_in_tid,  NULL, midi_in_thread_func, eng);
    if (eng->midi && eng->midi->h_ctrl) {
        pthread_create(&eng->midi_ctrl_tid, NULL, midi_ctrl_thread_func, eng);
        eng->ctrl_thread_started = 1;
    }
    eng->threads_started = 1;
    return 0;
}

void engine_destroy(SraEngine *eng) {
    if (!eng) return;
    if (eng->threads_started) {
        eng->stop_requested = 1;
        pthread_cancel(eng->midi_in_tid);
        if (eng->ctrl_thread_started)
            pthread_cancel(eng->midi_ctrl_tid);
        pthread_join(eng->engine_tid, NULL);
        pthread_join(eng->midi_in_tid, NULL);
        if (eng->ctrl_thread_started) {
            pthread_join(eng->midi_ctrl_tid, NULL);
            eng->ctrl_thread_started = 0;
        }
        eng->threads_started = 0;
        if (eng->sra) {
            sracore_command(eng->sra, SRA_CMD_STOP);
            midi_out_flush(eng);
        }
    }
    sracore_destroy(eng->sra);
    eng->sra = NULL;
    pthread_mutex_destroy(&eng->cs);
}

/* ------------------------------------------------------------------ */
/* MIDI output flush (drains libsracore queue → ALSA rawmidi OUT)      */
/* ------------------------------------------------------------------ */

void midi_out_flush(SraEngine *eng) {
    SRABYTE buf[3];
    int     n;
    while ((n = sracore_drain_output(eng->sra, buf)) > 0)
        snd_rawmidi_write(eng->midi->h_out, buf, (size_t)n);
}
