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

/* Called from inside sracore_step() to refresh now_usec.
   Implementation must call sracore_set_now_usec() before returning. */
typedef void (*SraTimerCb)(SraCore *sra, void *userdata);

typedef struct {
    SraChordCb on_chord;  /* may be NULL */
    SraTempoCb on_tempo;  /* may be NULL */
    SraErrorCb on_error;  /* must not be NULL */
    SraTimerCb on_timer;  /* must not be NULL */
    SraQuitCb  on_quit;   /* may be NULL */
    void      *userdata;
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

/* Install all four callbacks at once. */
void     sracore_set_callbacks(SraCore *sra, const SraCallbacks *cb);

/* Load the default style (style0.mid) and reset all engine state.
   sracore_set_channel() and sracore_set_callbacks() must be called first.
   Returns 0 on success, or the error code (see the table below) on
   failure; on_error has already been called with the same code.
   The caller decides what to do about it — the engine never exits.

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
