/* Internal header — NOT part of the public API.
   Include only inside libsracore .c files. */

#ifndef SRACORE_PRIVATE_H
#define SRACORE_PRIVATE_H

#include "sracore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SRACORE_VERSION "1.4"

/* ------------------------------------------------------------------ */
/* Sizes / limits                                                        */
/* ------------------------------------------------------------------ */
#define MAXQUEUE   768
#define MAXVOICE   64
#define STYLESIZE  176000

/* Chord kinds (Major/minor/7th), sessions per kind (Intro, Original,
   Fill->Variation, Variation, Fill->Original, Ending), and the largest
   number of bars any one session may hold - the IL/ML/EL limit.  Raised
   from 8 to 16 and then to 24 on 2026-11-27; every style array below is
   dimensioned by MAXBARS, so the range checks in sracore_style.c are
   the only other places that need to agree with it.

   MAXBEATS is the largest beats-per-bar value accepted.  Format A's own
   file format only ever used {2,3,4,6}, but that is a convention of
   that format, not an engine limit - `beat` is used only to subdivide a
   bar (see sracore_engine.c's fadeout window and sra_set_clock()), and
   both work for any value.  Raised to 18 so odd meters (9/8, 7/8, 5/8,
   7/16, 18/4 ...) can load. */
#define MAXKIND    3
#define MAXSESSION 6
#define MAXBARS    24
#define MAXBEATS   18

/* Fade Out: 127 equal steps from full to silent.  The step length used
   to be `tempo / 4` ticks, which made the whole fade 1905/ticks_per_
   quarter seconds - tempo-independent (intended) but inversely
   proportional to the style's tick resolution, so a .STY-derived style
   at division 1920 faded out in under a second.  The step length is now
   derived from `wait` so the fade always lasts FADEOUT_USEC; for the
   120-ticks-per-quarter styles the original formula was written for,
   the derived value comes out the same as `tempo / 4`. */
#define FADEOUT_STEPS 127
#define FADEOUT_USEC  15900000L

/* MIDI Clock (0xF8) is fixed by the MIDI spec at 24 pulses per quarter
   note.  The pulse used to be emitted every 5 ticks, which is exactly
   24 PPQN only at the 120-ticks-per-quarter resolution every format A
   style uses; a .STY-derived style at division 1920 would have sent
   384 PPQN, running any synced device 16x fast.  The divisor is now
   derived from the style's own ticks-per-quarter. */
#define MIDI_CLOCK_PPQN 24

/* ------------------------------------------------------------------ */
/* MIDI channel assignments used by the arranger                        */
/* ------------------------------------------------------------------ */
#define LOWER    0x0a
#define MBASS    0x02
#define ACC1     0x04
#define ACC2     0x05
#define ACC3     0x06
#define ACC4     0x07
#define ACC5     0x0b
#define ACC6     0x0c
#define ACCBASS  0x01
#define DRUM     0x09
#define SUBDRUM  0x08

/* GCV (General Chord Voicing), as written by stl2mid/sty2mid --sra 1:
   a Control Change on the part's own output channel, value 0 = off /
   127 = on, read back with the usual >= 64 threshold.  GCV on means
   "treat this channel as sustained tones" (e.g. Strings) - see
   sra_is_sustained().  The converters emit one at every bar head on
   every channel that has content in that segment, so the state is
   always refreshed before any note of that bar plays.

   This is the THIRD copy of this define (stl.c and sty.c each keep
   their own) - per the user's explicit instruction that it is NOT to
   be shared across the three, like the MIDI_CC_* defines in those
   files.  All three must be changed together.  The number was 102
   until 2026-11-27; see stl.c's own copy for why it moved. */
#define MIDI_CC_SRA_GCV 110u

/* ------------------------------------------------------------------ */
/* Control command note numbers (relative to sra->offset)               */
/* ------------------------------------------------------------------ */
#define CMD_SHIFT       96
#define CMD_FILLTO      95
#define CMD_FILLTV      93
#define CMD_START       94
#define CMD_IE          92
#define CMD_FADEOUT     90
#define CMD_INCTEMPO    87
#define CMD_DECTEMPO    85
#define CMD_CHMODE      91
#define CMD_CHMBASSV    89
#define CMD_CHACCV      88
#define CMD_CHACCBASSV  86
#define CMD_CHDRUMV     84
#define CMD_COMMANDU    96
#define CMD_COMMANDD    92
#define CMD_SHCOMMANDD  84
#define CMD_UPPERD      60
#define CMD_INCPATCH    23
#define CMD_DECPATCH    21

/* ------------------------------------------------------------------ */
/* Chord type identifiers (index into CHORD_TABLE in sracore_chord.c)   */
/* ------------------------------------------------------------------ */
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

/* ------------------------------------------------------------------ */
/* Style file formats                                                    */
/* ------------------------------------------------------------------ */
/* SRA format A: the original styleN.mid layout.  Its five parameters
   (tempo/beat/IL/ML/EL) are carried as the velocities of a run of
   Note On events on channel 0, note 0, found by scanning the raw byte
   stream for the 0x90 0x00 marker.  Channel 0 is never used by the
   style body (it is not in the channel whitelist), so it is in effect
   reserved for this header.

   SRA format B: the output of `stl2mid --sra 2` / `sty2mid --sra 2`.
   It carries an explicit Sequencer-Specific meta event at tick 0,
   payload ASCII "SRA" + 21 big-endian 16-bit values.  Its signature is
   far stronger than format A's two-byte marker, so it is tested first. */
typedef enum {
    SRA_FMT_UNKNOWN = 0,
    SRA_FMT_A,
    SRA_FMT_B
} SraStyleFormat;

#define SRA_B_SLOT_COUNT   18
#define SRA_B_VALUE_COUNT  (3 + SRA_B_SLOT_COUNT)   /* 21 */
#define SRA_B_PAYLOAD_LEN  (3 + 2 * SRA_B_VALUE_COUNT)  /* "SRA" + 42 = 45 */

/* The 18 slots come in three groups of six, and a group is exactly the
   engine's own six sessions (Intro, Original, Fill->Variation,
   Variation, Fill->Original, Ending):

     group 1  slots  1-6   IntroA MainA FillInA MainB FillInB EndingA
     group 2  slots  7-12  IntroB MainC FillInC MainD FillInD EndingB
     group 3  slots 13-18  IntroC EndingC IntroD EndingD FillInE Break

   In the converted file the segments appear as group 1 x 3 chords
   (18 segments), then group 2 x 3 chords, after one leading blank bar.
   Group 3 is not the same shape (no Main/Fill pairs) and has no place
   in the engine's model.

   SRA_B_GROUP selects which group the engine loads.  Group 2 is reached
   by parsing group 1 first and throwing it away, so both groups have to
   be well-formed. */
#define SRA_B_GROUP       2
#define SRA_B_GROUP_BASE  ((SRA_B_GROUP - 1) * 6)

/* Offsets within a group. */
enum {
    SRA_B_INTRO_A = 0, SRA_B_MAIN_A,  SRA_B_FILL_A,
    SRA_B_MAIN_B,      SRA_B_FILL_B,  SRA_B_ENDING_A
};

typedef struct {
    int  smf_format;              /* MThd format field (must be 0)      */
    long division;                /* MThd division (ticks per quarter)  */
    int  tempo_bpm;
    int  note_value;              /* which note value counts as one beat */
    int  beats_per_bar;
    int  slot[SRA_B_SLOT_COUNT];  /* bar count per slot, 0 = absent     */
    size_t body_pos;              /* offset of the first event after the
                                     tick-0 meta block                  */
    long body_tick;               /* that event's absolute tick         */
} SraFormatB;

/* ------------------------------------------------------------------ */
/* Style rollback snapshot                                               */
/* ------------------------------------------------------------------ */
/* sra_load_style() overwrites the style buffer and all style metadata
   in place, and several of its validity checks only fire after that has
   already happened.  A snapshot is taken on entry so that a failed load
   can restore the style that was playing instead of leaving the engine
   with a half-parsed one.  Allocated once in sracore_init(); if that
   allocation fails the engine still runs, only without rollback.       */
typedef struct {
    SRABYTE tempo, beat, il, ml, el;
    SRABYTE note_value;
    SRABYTE last_sty_msg;
    long    t_time, a_time, b_time;
    char    style_name[16];
    long    sty_ptr[MAXKIND][MAXSESSION][MAXBARS];
    SRABYTE sty_session_init[MAXKIND][MAXSESSION][MAXBARS][16][3];
    SRABYTE sty_session_note[MAXKIND][MAXSESSION][MAXBARS][MAXVOICE / 2][3];
    SRABYTE style_buf[STYLESIZE];
    SraStyleFormat style_format;
    SRABYTE gcv[16];
} SraStyleBackup;

/* ------------------------------------------------------------------ */
/* Full engine state struct                                              */
/* ------------------------------------------------------------------ */
struct SraCore {
    /* MIDI channel routing */
    int  key_ch;
    int  offset, offset2, offset3, offset4;

    /* Key tracking for chord detection */
    SRABYTE key_on[5][2];   /* [slot][0=note, 1=velocity], sorted ascending by note */
    SRABYTE key_off[5];     /* notes to silence on chord change */
    int     key_on_count;
    int     key_off_count;
    int     key_change;

    /* MIDI output ring buffer (also used for chord read-back, see sracore.c) */
    SRABYTE queue[MAXQUEUE];
    int     que_h;          /* consumer head */
    int     que_t;          /* producer tail */
    int     que_lock;

    /* Active polyphonic voices */
    SRABYTE voice[MAXVOICE][3]; /* [slot][0=status, 1=note, 2=velocity] */
    int     voice_lock;
    int     voice_count;

    /* Timing */
    long t_time;        /* ticks per bar                (TTimee) */
    long a_time;        /* current tick in bar          (ATime)  */
    long b_time;        /* style reader tick position   (BTime)  */
    long wait;          /* usec per tick, from tempo    (Wait)   */
    long wait2;         /* accumulated usec             (Wait2)  */
    long now_usec;      /* platform clock, set by timer (NOWUSEC)*/
    long clock;         /* reference usec for delta     (Clock)  */
    long clock2;        /* fadeout sub-counter          (Clock2) */
    long fade_step;     /* ticks per fadeout step, from sra_set_clock */
    long clock_div;     /* ticks per MIDI Clock pulse, from sra_set_clock */
    long clock5;        /* MIDI Clock sub-counter (own counter so chord
                           detection keeps its original 5-tick cadence) */
    long clock3;        /* MIDI clock sub-counter       (Clock3) */
    long clock4;        /* delta scratch                (Clock4) */
    long session;
    long session_time;

    /* Style metadata.  `tempo` is quarter-note BPM; `beat` is beats per
       bar; `note_value` is which note value counts as one beat (4 for
       x/4, 8 for x/8 - format A has no denominator and is always 4). */
    SRABYTE tempo, beat, il, ml, el;
    SRABYTE note_value;

    /* Chord state */
    SRABYTE          chord_change;
    SRABYTE          chord_c;          /* chord is sounding */
    SRABYTE          chordd;           /* chord root 0-11 */
    SRABYTE          chord_k;          /* kind: 0=major 1=minor 2=other */
    const signed char *chord_v;        /* voicing offset table [12] */
    SRABYTE          bass;             /* bass note 0-11 */
    SRABYTE          bass_o;           /* tracked bass MIDI note */
    int              bass_lock;

    /* Part on/off flags */
    SRABYTE mbass_vf, acc_vf, acc_bass_vf, drum_vf;

    /* Transport / arrangement flags */
    SRABYTE clock_f, var_f, sync_f, start_f, fill_f;
    SRABYTE ief, ief2, shift_f, mode, func;
    int     fadeout_f;

    /* Current MIDI message scratch */
    SRABYTE msg;
    SRABYTE key_v;
    SRABYTE last_sty_msg;
    SRABYTE patch;

    /* Each channel's current Expression (CC 11) level - what that part
       is *meant* to be playing at.  Fade Out scales this rather than
       overwriting it, so a part already sitting below full volume fades
       from where it is instead of jumping up to the fade's own starting
       value first.  Seeded by sra_reset() and kept current from the
       style's own CC 11 events (see sra_dump_sty()); deliberately NOT
       updated while a fade is running, so the fade curve stays
       monotonic and cancelling a fade restores the pre-fade levels. */
    SRABYTE expr[16];

    /* Per-channel program tracking */
    SRABYTE prog[16][3];
    SRABYTE prog_t[16][3];

    /* Style file data */
    char    style_name[16];
    SRABYTE sty_session_init[MAXKIND][MAXSESSION][MAXBARS][16][3];
    SRABYTE sty_session_note[MAXKIND][MAXSESSION][MAXBARS][MAXVOICE / 2][3];
    char    chord_name[12];
    long    sty_ptr[MAXKIND][MAXSESSION][MAXBARS];
    long    sty_index;      /* current read offset into style_buf */
    SRABYTE *style_buf;     /* malloc'd STYLESIZE bytes */

    /* Which format the currently-loaded style came from.  This is what
       decides how "sustained tones" are identified - see
       sra_is_sustained(). */
    SraStyleFormat style_format;

    /* Per-channel GCV state, format B only: nonzero = this channel's
       notes are sustained tones.  Updated from the style's own
       MIDI_CC_SRA_GCV events, both while the style is being parsed
       (sra_make_session_note()) and during playback
       (sra_count_note()/sra_dump_sty()). */
    SRABYTE gcv[16];

    /* Style rollback (NULL if the snapshot could not be allocated) */
    SraStyleBackup *backup;
    int             backup_valid;   /* a loaded style is held in *backup */

    /* Error / shutdown state */
    int last_error;
    int quit_f;

    /* Callbacks */
    SraCallbacks cb;
};

/* ------------------------------------------------------------------ */
/* Internal function declarations (across all translation units)        */
/* ------------------------------------------------------------------ */

/* sracore.c */
void sra_append(SraCore *sra, SRABYTE b);

/* Record an error code and notify the host.  Returns normally — callers
   must handle the failure themselves (the engine never exits). */
void sra_do_error(SraCore *sra, int code);

/* Record a shutdown request from the keyboard and notify the host. */
void sra_request_quit(SraCore *sra);

/* sracore_chord.c */
void sra_chord_off(SraCore *sra);
void sra_chord_on(SraCore *sra);
void sra_set_chord(SraCore *sra, SRABYTE root, ChordTypeId type);
void sra_check_key_on(SraCore *sra);
void sra_check_key_off(SraCore *sra);
void sra_check_chord(SraCore *sra, int vel);
void sra_make_chord(SraCore *sra);
int  sra_comp_chord(SraCore *sra, int n,
                    SRABYTE a, SRABYTE b, SRABYTE c, SRABYTE d, SRABYTE e);
void sra_set_note_name(char *buf, SRABYTE note);

/* sracore_style.c */
void sra_set_clock(SraCore *sra);
int  sra_load_style(SraCore *sra, int style_num);
int  sra_is_sustained(const SraCore *sra, SRABYTE status_or_channel);

/* This channel's Expression value scaled to a fade level of 0-127:
   127 gives the channel's own sra->expr[] back unchanged, 0 gives
   silence.  See SraCore::expr for why Fade Out scales instead of
   overwriting. */
SRABYTE sra_fade_expr(const SraCore *sra, SRABYTE channel, int level);
void sra_clear_session(SraCore *sra);
void sra_make_session_init(SraCore *sra, long ind, int k, int s, int st);
void sra_make_session_note(SraCore *sra, long ind);
void sra_save_session_note(SraCore *sra, int k, int s, int st);
void sra_move_com(SraCore *sra, long a, long b);
void sra_inc_voice(SraCore *sra, SRABYTE cmd, SRABYTE note, SRABYTE vel);
void sra_dec_voice(SraCore *sra, SRABYTE cmd, SRABYTE note);
void sra_all_note_off(SraCore *sra);
void sra_lower_on(SraCore *sra);
void sra_lower_off(SraCore *sra);
void sra_prog_change(SraCore *sra, SRABYTE ch);
void sra_reset(SraCore *sra, int full);
void sra_style_backup_save(SraCore *sra);
int  sra_style_backup_restore(SraCore *sra);

/* sracore_engine.c */
void sra_step(SraCore *sra);
void sra_dump_sty(SraCore *sra);
void sra_count_note(SraCore *sra);
void sra_check_com(SraCore *sra);

#endif /* SRACORE_PRIVATE_H */
