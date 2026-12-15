/* libsracore — Software-based Real-time Arranger core engine by ZZ-Denis @ NazoMusic
   Public API header.  Compile: see libsracore/README or Makefile.
   All internal state is hidden behind an opaque pointer. */

#ifndef SRACORE_H
#define SRACORE_H

#include <stddef.h>

#ifndef SRACORE_BYTE_DEFINED
typedef unsigned char SRABYTE;
#define SRACORE_BYTE_DEFINED
#endif

/* ------------------------------------------------------------------ */
/* Opaque engine object                                                 */
/* ------------------------------------------------------------------ */
typedef struct SraCore SraCore;

/* ------------------------------------------------------------------ */
/* Callback signatures                                                  */
/* ------------------------------------------------------------------ */

/* Called whenever the current chord name changes (display update) */
typedef void (*SraChordCb)(SraCore *sra, void *userdata);

/* Called whenever tempo changes (display update) */
typedef void (*SraTempoCb)(SraCore *sra, void *userdata);

/* Called whenever the loaded style's time signature changes (display update) */
typedef void (*SraTimeSigCb)(SraCore *sra, void *userdata);

/* Called whenever the current beat changes during playback (1..beats_per_bar),
   or resets to 0 when playback stops. */
typedef void (*SraBeatCb)(SraCore *sra, void *userdata);

/* Called when the engine reports an error.
   The callback MAY return: the engine no longer terminates the process.
   A style-load failure (codes 1-7) is recoverable — the previously loaded
   style is rolled back and playback continues — so the implementation
   should only display the code.  A failure returned by sracore_init() is
   the caller's to act on. */
typedef void (*SraErrorCb)(SraCore *sra, int code, void *userdata);

/* Called when the player asks to shut down from the MIDI keyboard
   (Function mode + Shift).  This is a normal exit request, not an error.
   The implementation should begin an orderly shutdown; it may return.
   May be NULL, in which case only sracore_should_quit() reports it. */
typedef void (*SraQuitCb)(SraCore *sra, void *userdata);

/* Chord type identifiers (for sracore_set_chord / on_chord_detect). */
typedef enum {
    CHORD_X = 0,
    CHORD_X6, CHORD_X7, CHORD_XMAJ7, CHORD_X9, CHORD_XADD9, CHORD_XMAJ9,
    CHORD_XSUS4, CHORD_X7SUS4,
    CHORD_XM, CHORD_XM6, CHORD_XM7, CHORD_XM9, CHORD_XMADD9,
    CHORD_XMSUS4, CHORD_XM7SUS4,
    CHORD_XAUG, CHORD_XDIM, CHORD_XDIM7, CHORD_XM75B,
    CHORD_XSUS, CHORD_X7SUS,
    CHORD_COUNT
} ChordTypeId;

/* Optional custom chord recognizer hook called when held chord keys change.
   `notes` holds `count` held MIDI note numbers sorted ascending.
   Call sracore_set_chord() inside and return non-zero to override the
   built-in recognizer, or return 0 to fall back to the built-in one. */
typedef int (*SraChordDetectCb)(SraCore *sra, const SRABYTE *notes,
                                int count, void *userdata);

/* Called from inside sracore_step() to refresh now_usec.
   Implementation must call sracore_set_now_usec() before returning. */
typedef void (*SraTimerCb)(SraCore *sra, void *userdata);

typedef struct {
    SraChordCb       on_chord;        /* may be NULL */
    SraTempoCb       on_tempo;        /* may be NULL */
    SraTimeSigCb     on_time_sig;     /* may be NULL */
    SraBeatCb        on_beat;         /* may be NULL */
    SraErrorCb       on_error;        /* must not be NULL */
    SraTimerCb       on_timer;        /* must not be NULL */
    SraQuitCb        on_quit;         /* may be NULL */
    SraChordDetectCb on_chord_detect; /* may be NULL */
    void            *userdata;
} SraCallbacks;

/* ------------------------------------------------------------------ */
/* Lifecycle                                                            */
/* ------------------------------------------------------------------ */

/* Allocate and zero-initialise a new engine instance.
   Returns NULL on malloc failure. */
SraCore *sracore_create(void);

/* Free all resources including the style buffer. */
void     sracore_destroy(SraCore *sra);

/* Set MIDI channel (0-15) and semitone transposition offset.
   Must be called before sracore_init(). */
void     sracore_set_channel(SraCore *sra, int channel, int offset);

/* Set left/right-hand keyboard split note (clamped to 1..127, default 60 = C4).
   Notes strictly below this threshold drive left-hand chord detection;
   notes at or above it pass through as right-hand melody.
   May be called before or after sracore_init(). */
void     sracore_set_split_point(SraCore *sra, int note);
int      sracore_get_split_point(const SraCore *sra);

/* Install all four callbacks at once. */
void     sracore_set_callbacks(SraCore *sra, const SraCallbacks *cb);

/* Initialise the engine instance and reset all state without loading
   any style file.  sracore_set_channel() and sracore_set_callbacks()
   must be called first.  After sracore_init() succeeds, load a style
   with sracore_load_style() or sracore_load_style_memory().
   Returns 0 on success, or 1 on out-of-memory.

   Style-load error codes (reported via on_error on load failure):
     1  style file not found, unreadable, or out of memory
     2  style file format invalid (no 0x90 0x00 header)
     3  style parameter out of range (tempo/beat/IL/ML/EL)
     4  style uses an invalid MIDI channel
     5  style measure data incomplete
     6  style measure count does not match IL/ML/EL
     7  style data exceeds the internal buffer                        */
int      sracore_init(SraCore *sra);

/* ------------------------------------------------------------------ */
/* Real-time step  (call from a high-priority thread)                  */
/* ------------------------------------------------------------------ */

/* Advance the arranger by one time slice.
   Internally calls on_timer to refresh now_usec, then processes
   timing, session transitions, and chord voicing. */
void sracore_step(SraCore *sra);

/* ------------------------------------------------------------------ */
/* MIDI input  (call under the same critical section as sracore_step)  */
/* ------------------------------------------------------------------ */

/* Feed one decoded MIDI message from the keyboard into the engine.
   raw_status: status byte as received (channel bits will be replaced).
   data1, data2: data bytes (data2 ignored for single-data messages). */
void sracore_midi_in(SraCore *sra,
                     SRABYTE raw_status, SRABYTE data1, SRABYTE data2);

/* Feed one decoded MIDI message from the dedicated MIDI CTRL input
   device into the engine.  Only checks ctrl.cfg CTRL_SRA_CMD_* rules
   using raw_status (channel preserved); never emits any notes or audio
   events.  Returns 1 if a command matched and executed, 0 otherwise. */
int  sracore_midi_ctrl_in(SraCore *sra,
                          SRABYTE raw_status, SRABYTE data1, SRABYTE data2);

/* ------------------------------------------------------------------ */
/* MIDI output  (call under the same critical section as sracore_step) */
/* ------------------------------------------------------------------ */

/* Read the next MIDI message from the output queue.
   Writes up to 3 bytes into buf[0..2].
   Returns the number of bytes written (1-3), or 0 if queue is empty. */
int sracore_drain_output(SraCore *sra, SRABYTE buf[3]);

/* ------------------------------------------------------------------ */
/* Clock  (call from the on_timer callback)                             */
/* ------------------------------------------------------------------ */

/* Replace the engine's notion of "current time" (in microseconds).
   Typically called by on_timer via QueryPerformanceCounter. */
void sracore_set_now_usec(SraCore *sra, long usec);

/* Return the last value set by sracore_set_now_usec(). */
long sracore_get_now_usec(const SraCore *sra);

/* True when no tick is due yet, i.e. the engine has caught up with real
   time.  The caller may then yield (sleep 1 ms) instead of spinning.

   This is a CPU throttle, not a timing mechanism: the engine's clock is
   the elapsed microseconds accumulated inside sracore_step(), so a
   yield that overruns several ticks loses no time - the backlog is
   worked off by the next few calls, which do not yield because a tick
   is then due.  Sleeping therefore does not have to be shorter than one
   tick, and must not be made conditional on that: a style with a high
   tick resolution can have ticks far shorter than the 1 ms sleep
   granularity (at 1920 ticks per quarter and 120 BPM a tick is 260 us -
   less than the 960 us a 3-byte MIDI message occupies on the wire), and
   the earlier `Wait2 > 1000` form could never be satisfied there, so the
   real-time thread never yielded at all.  Worst-case lateness is one
   sleep granularity either way. */
int  sracore_is_ahead(const SraCore *sra);

/* ------------------------------------------------------------------ */
/* Display queries  (safe to call from any thread)                      */
/* ------------------------------------------------------------------ */

/* Current chord name string, e.g. "Cm7", "F#maj9/C#".
   Points into engine-owned storage; copy if you need to keep it. */
const char *sracore_chord_name(const SraCore *sra);

/* Current tempo value as stored in the style file (raw, not BPM).
   Displayed BPM = tempo. */
SRABYTE sracore_tempo(const SraCore *sra);

/* Current time signature numerator (beats per bar, 1..18) and
   denominator (beat unit: 2, 4, 8, or 16; format A is always x/4). */
SRABYTE sracore_beats_per_bar(const SraCore *sra);
SRABYTE sracore_note_value(const SraCore *sra);

/* Current beat within the bar during playback (1..beats_per_bar),
   or 0 when stopped. */
int sracore_current_beat(const SraCore *sra);

/* Current beat indicator string, e.g. "@..", ".@.", "..@" for 3/4,
   or "" (empty string) before playback starts / after playback ends.
   Points into engine-owned storage; copy if you need to keep it. */
const char *sracore_beat_str(const SraCore *sra);

/* Full engine status snapshot filled by sracore_get_status(). */
typedef struct {
    /* Style & basic metadata */
    int     style_loaded;       /* 0 = none loaded, 1 = loaded             */
    char    style_name[16];     /* e.g. "style0.mid", "<mem.sty>"          */
    int     tempo;              /* 20..250 BPM                             */
    int     beats_per_bar;      /* 1..18                                   */
    int     note_value;         /* 2, 4, 8, or 16                          */
    SRABYTE section_bars[18];   /* bars per slot 0..17 (0 = absent)        */

    /* Playback & section progress */
    int     playing;            /* 0 = stopped, 1 = playing                */
    int     sync_start;         /* 1 = Sync Start armed                    */
    int     fadeout;            /* 1 = fade-out active                     */
    int     fill_pending;       /* 1 = Fill-In / Break queued              */
    int     ie_pending;         /* 1 = Intro / Ending queued               */
    int     active_slot;        /* playing slot 0..17, or -1 when stopped  */
    int     pending_main_slot;  /* deferred next-bar Main slot, or -1      */
    int     current_bar;        /* 1..total_bars while playing, 0 stopped  */
    int     total_bars;         /* bars in active section, 0 stopped       */
    int     current_beat;       /* 1..beats_per_bar while playing, 0 stop  */
    char    beat_str[20];       /* "@..", ".@.", etc., or ""               */

    /* Chord state */
    char    chord_name[12];     /* e.g. "Cm7", "F#maj9/C#", or ""          */
    int     chord_active;       /* 1 = chord sounding                      */

    /* Part & feature toggles (0/1) */
    int     part_mbass;
    int     part_acc;
    int     part_acc_bass;
    int     part_drum;
    int     midi_clock;
    int     fill_switch;
    int     chord_mode;
    int     on_bass;            /* 1 = detect slash bass, 0 = root bass */
    int     func_mode;

    /* Pitch, patch & channel settings */
    int     key_channel;        /* 0..15                                   */
    int     transpose;          /* -6..+6 semitones                        */
    int     octave_offset;      /* -12 / 0 / +12                           */
    int     lower_octave_offset;/* -12 / 0 / +12                           */
    int     melody_patch;       /* 0..127                                  */

    /* Error & shutdown flags */
    int     last_error;         /* most recent error code, 0 if none       */
    int     should_quit;        /* 1 = quit requested                      */
} SraStatus;

/* Fill `out` with a complete snapshot of the engine's current state.
   Returns 1 on success, 0 if sra or out is NULL. */
int sracore_get_status(const SraCore *sra, SraStatus *out);

/* ------------------------------------------------------------------ */
/* External command / style control                                     */
/* (call under the same critical section as sracore_step)               */
/* ------------------------------------------------------------------ */

typedef enum {
    SRA_CMD_START = 0,         /* Toggle Start / Stop                    */
    SRA_CMD_STOP,              /* Stop playback if running               */
    SRA_CMD_SYNC_START,        /* Arm Sync Start (stopped) / Clear chord (playing) */
    SRA_CMD_INTRO_ENDING_A,    /* Queue Intro A (stopped) / Ending A     */
    SRA_CMD_INTRO_ENDING_B,    /* Queue Intro B (stopped) / Ending B     */
    SRA_CMD_INTRO_ENDING_C,    /* Queue Intro C (stopped) / Ending C     */
    SRA_CMD_INTRO_ENDING_D,    /* Queue Intro D (stopped) / Ending D     */
    SRA_CMD_BREAK,             /* Trigger Break (fallback to Fill-In)    */
    SRA_CMD_FILL_A,            /* Fill A (into Main B / Variation)       */
    SRA_CMD_FILL_B,            /* Fill B (into Main A / Original)        */
    SRA_CMD_FILL_C,            /* Fill C (into Main D / Variation)       */
    SRA_CMD_FILL_D,            /* Fill D (into Main C / Original)        */
    SRA_CMD_MAIN_A,            /* Switch to Main A without fill          */
    SRA_CMD_MAIN_B,            /* Switch to Main B without fill          */
    SRA_CMD_MAIN_C,            /* Switch to Main C without fill          */
    SRA_CMD_MAIN_D,            /* Switch to Main D without fill          */
    SRA_CMD_FADEOUT,           /* Toggle Fade Out                        */
    SRA_CMD_TEMPO_UP,          /* Increase tempo by 1 BPM                */
    SRA_CMD_TEMPO_DOWN,        /* Decrease tempo by 1 BPM                */
    SRA_CMD_CHORD_MODE,        /* Toggle chord detection mode            */
    SRA_CMD_TOGGLE_MBASS,      /* Toggle Manual Bass part                */
    SRA_CMD_TOGGLE_ACC,        /* Toggle Accompaniment parts             */
    SRA_CMD_TOGGLE_ACCBASS,    /* Toggle Auto Bass part                  */
    SRA_CMD_TOGGLE_DRUM,       /* Toggle Drum / SubDrum parts            */
    SRA_CMD_TOGGLE_CLOCK,      /* Toggle MIDI Clock (0xF8/FA/FC) output  */
    SRA_CMD_TOGGLE_FILL_SWITCH,/* Toggle Main switch after Fill-In (on)  */
    SRA_CMD_RESET,             /* Send MIDI reset                        */
    SRA_CMD_OCTAVE_SHIFT,      /* Cycle keyboard octave offset (-12/0/12)*/
    SRA_CMD_LOWER_OCTAVE_SHIFT,/* Cycle Lower octave offset (-12/0/12)   */
    SRA_CMD_TRANSPOSE_UP,      /* Transpose +1 semitone                  */
    SRA_CMD_TRANSPOSE_DOWN,    /* Transpose -1 semitone                  */
    SRA_CMD_PATCH_UP,          /* Upper melody patch +1                  */
    SRA_CMD_PATCH_DOWN,        /* Upper melody patch -1                  */
    SRA_CMD_SET_TEMPO,         /* Set tempo (clamped to 20..250 BPM)     */
    SRA_CMD_FUNC_MODE_ON,      /* Enter Function mode                    */
    SRA_CMD_FUNC_MODE_OFF,     /* Exit Function mode                     */
    SRA_CMD_QUIT,              /* Request orderly shutdown               */
    SRA_CMD_TOGGLE_ON_BASS,    /* Toggle slash / On-Bass chord detection */
    SRA_CMD_COUNT
} SraCommand;

/* Trigger a command by enum ID.  Returns 1 if valid and executed, 0 if
   sra is NULL or cmd is out of range. */
int sracore_command(SraCore *sra, SraCommand cmd);

/* Set tempo directly (clamped to 20..250 BPM) via SRA_CMD_SET_TEMPO.
   Returns 1 on success, 0 if sra is NULL. */
int sracore_set_tempo(SraCore *sra, int bpm);

/* Trigger a command by name (case-insensitive, e.g. "START", "FILLIN",
   "FILL_ORIGINAL", "SYNC_START", "TEMPO_UP", or "LOAD_STYLE <num>").
   Returns 1 if recognised and executed (for LOAD_STYLE, 1 on load
   success and 0 on failure), or 0 if unknown / invalid. */
int sracore_command_by_name(SraCore *sra, const char *name);

/* Canonical command name for cmd, or NULL if out of range. */
const char *sracore_command_name(SraCommand cmd);

/* Apply a recognized chord (typically from on_chord_detect):
   `root` is 0..11 (C..B), `bass` is 0..11 (or < 0 to auto-pick from held
   lowest key when on_bass is enabled), and `type` is 0..CHORD_COUNT-1. */
void sracore_set_chord(SraCore *sra, int root, int bass, ChordTypeId type);

/* Load style number N (0..127) directly without entering Function mode.
   Returns 1 on success, 0 on failure (after calling on_error and
   rolling back the previous style). */
int sracore_load_style(SraCore *sra, int style_num);

typedef enum {
    SRA_SRC_AUTO = 0, /* Auto-detect: .mid (Format A/B), .stl, or .sty/.prs */
    SRA_SRC_MID,      /* Standard MIDI File (SRA format A or B)            */
    SRA_SRC_STL,      /* Roland .STL                                       */
    SRA_SRC_STY       /* Yamaha .STY / .PRS                                */
} SraStyleSource;

/* Load style from an in-memory byte stream (.mid, .stl, or .sty/.prs).
   `data` must be non-NULL and `len > 0`.
   `src_type` may be SRA_SRC_AUTO for automatic format detection or an
   explicit SraStyleSource.  The caller retains ownership of `data` and
   may free it as soon as this function returns.
   Returns 1 on success, 0 on failure (after calling on_error and
   rolling back the previous style). */
int sracore_load_style_memory(SraCore *sra, const void *data, size_t len,
                              SraStyleSource src_type);

/* ------------------------------------------------------------------ */
/* Error / shutdown state                                               */
/* ------------------------------------------------------------------ */

/* The most recent error code passed to on_error, or 0 if none.
   Cleared by sracore_clear_error(). */
int sracore_last_error(const SraCore *sra);

/* Reset the stored error code to 0. */
void sracore_clear_error(SraCore *sra);

/* Non-zero once the player has asked to shut down from the keyboard
   (Function mode + Shift).  A host that leaves on_quit NULL can poll
   this from its main loop instead. */
int sracore_should_quit(const SraCore *sra);

#endif /* SRACORE_H */
