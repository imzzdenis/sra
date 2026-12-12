/* sra_engine_win.c — Windows real-time engine thread; bridges libsracore */

#include "sra_engine.h"
#include "midi_msg.h"

/* ------------------------------------------------------------------ */
/* libsracore callbacks                                                 */
/* ------------------------------------------------------------------ */

static void cb_timer(SraCore *sra, void *userdata) {
    SraEngine     *eng = (SraEngine *)userdata;
    LARGE_INTEGER  tick;
    QueryPerformanceCounter(&tick);
    sracore_set_now_usec(sra,
        (long)((tick.QuadPart * 1000000LL / eng->freq.QuadPart) % 1000000000LL));
}

static void cb_chord(SraCore *sra, void *userdata) {
    SraEngine *eng = (SraEngine *)userdata;
    (void)sra;
    InvalidateRect(eng->hwnd, NULL, TRUE);
    UpdateWindow(eng->hwnd);
}

static void cb_tempo(SraCore *sra, void *userdata) {
    SraEngine *eng = (SraEngine *)userdata;
    (void)sra;
    InvalidateRect(eng->hwnd, NULL, TRUE);
    UpdateWindow(eng->hwnd);
}

static void cb_time_sig(SraCore *sra, void *userdata) {
    SraEngine *eng = (SraEngine *)userdata;
    (void)sra;
    InvalidateRect(eng->hwnd, NULL, TRUE);
    UpdateWindow(eng->hwnd);
}

static void cb_beat(SraCore *sra, void *userdata) {
    SraEngine *eng = (SraEngine *)userdata;
    (void)sra;
    InvalidateRect(eng->hwnd, NULL, TRUE);
    UpdateWindow(eng->hwnd);
}

/* Recoverable: libsracore has already rolled the previous style back
   and keeps playing, so only report the code.  A failure during
   startup is caught by engine_start()'s return value instead. */
static void cb_error(SraCore *sra, int code, void *userdata) {
    char msg[32];
    (void)sra; (void)userdata;
    sprintf(msg, "ERROR(%d)", code);
    MessageBox(0, msg, "SRA Error", MB_OK | MB_ICONERROR);
}

/* Function mode + Shift on the keyboard (or SRA_CMD_QUIT): flush any
   pending NoteOffs and post WM_CLOSE to the window. */
static void cb_quit(SraCore *sra, void *userdata) {
    SraEngine *eng = (SraEngine *)userdata;
    (void)sra;
    if (eng) midi_out_flush(eng);
    PostMessage(eng->hwnd, WM_CLOSE, 0, 0);
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                            */
/* ------------------------------------------------------------------ */

void engine_init(SraEngine *eng, MidiDevice *midi, void *platform_ctx) {
    eng->midi            = midi;
    eng->hwnd            = (HWND)platform_ctx;
    eng->sra             = sracore_create();
    eng->engine_thread_h = NULL;
    eng->stop_requested  = 0;
    eng->threads_started = 0;
    if (!eng->sra) {
        MessageBox(0, "Out of memory", "SRA", MB_OK | MB_ICONERROR);
        exit(1);
    }
    InitializeCriticalSection(&eng->cs);
}

int engine_start(SraEngine *eng, int key_ch, int offset, int split_point) {
    SraCallbacks cb = {0};
    int err;

    QueryPerformanceFrequency(&eng->freq);

    cb.on_chord    = cb_chord;
    cb.on_tempo    = cb_tempo;
    cb.on_time_sig = cb_time_sig;
    cb.on_beat     = cb_beat;
    cb.on_error    = cb_error;
    cb.on_timer    = cb_timer;
    cb.on_quit     = cb_quit;
    cb.userdata  = eng;

    sracore_set_callbacks(eng->sra, &cb);
    sracore_set_channel(eng->sra, key_ch, offset);
    sracore_set_split_point(eng->sra, split_point);
    if ((err = sracore_init(eng->sra)) != 0)
        return err;   /* no thread started; caller reports and exits */
    if (!sracore_load_style(eng->sra, 0))
        return sracore_last_error(eng->sra) ? sracore_last_error(eng->sra) : 1;

    SetPriorityClass(GetCurrentProcess(), REALTIME_PRIORITY_CLASS);
    eng->engine_thread_h = CreateThread(NULL, 0, engine_thread, eng, 0, &eng->engine_tid);
    if (!eng->engine_thread_h)
        return 999;   /* thread creation failed */
    eng->threads_started = 1;
    return 0;
}

void engine_destroy(SraEngine *eng) {
    if (!eng) return;
    if (eng->threads_started) {
        eng->stop_requested = 1;
        if (eng->engine_thread_h) {
            WaitForSingleObject(eng->engine_thread_h, 1000);
            CloseHandle(eng->engine_thread_h);
            eng->engine_thread_h = NULL;
        }
        eng->threads_started = 0;
        if (eng->sra) {
            sracore_command(eng->sra, SRA_CMD_STOP);
            midi_out_flush(eng);
        }
    }
    sracore_destroy(eng->sra);
    eng->sra = NULL;
    DeleteCriticalSection(&eng->cs);
}

/* ------------------------------------------------------------------ */
/* Real-time thread                                                     */
/* ------------------------------------------------------------------ */

DWORD WINAPI engine_thread(LPVOID param) {
    SraEngine *eng = (SraEngine *)param;
    long last_usec;

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    while (!eng->stop_requested) {
        last_usec = sracore_get_now_usec(eng->sra);

        EnterCriticalSection(&eng->cs);
        while (last_usec == sracore_get_now_usec(eng->sra))
            sracore_step(eng->sra);
        LeaveCriticalSection(&eng->cs);

        /* Yield 1 ms when the engine is generating events ahead of time. */
        if (sracore_is_ahead(eng->sra)) Sleep(1);

        EnterCriticalSection(&eng->cs);
        midi_out_flush(eng);
        LeaveCriticalSection(&eng->cs);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* MIDI output flush (drains libsracore queue → winmm MIDI OUT)        */
/* ------------------------------------------------------------------ */

void midi_out_flush(SraEngine *eng) {
    SRABYTE buf[3];
    int     n, i;
    while ((n = sracore_drain_output(eng->sra, buf)) > 0) {
        DWORD msg = 0;
        for (i = 0; i < n; i++) msg |= (DWORD)buf[i] << (i * 8);
        midiOutShortMsg(eng->midi->h_out, msg);
    }
}
