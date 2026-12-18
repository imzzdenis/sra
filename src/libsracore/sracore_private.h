/* Internal header — NOT part of the public API.
   Include only inside libsracore .c files. */

#ifndef SRACORE_PRIVATE_H
#define SRACORE_PRIVATE_H

#include "sracore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SRACORE_VERSION "1.18"

/* ------------------------------------------------------------------ */
/* Sizes / limits                                                        */
/* ------------------------------------------------------------------ */
#define MAXQUEUE   768

/* Avoid emitting duplicate MIDI Program Change (0xCn), Pitch Bend
   (0xEn), and Control Change (0xBn) messages from the output queue
   when the value on that channel / controller has not changed since the
   last transmission.  Set to 0 to disable filtering. */
#ifndef SRA_DEDUP_PC_PB_CC
#define SRA_DEDUP_PC_PB_CC 1
#endif

/* Avoid emitting duplicate MIDI Note Off (0x8n, or 0x9n with velocity 0)
   messages from the output queue when that (channel, note) is not
   currently sounding.  Set to 0 to disable filtering. */
#ifndef SRA_DEDUP_NOTEOFF
#define SRA_DEDUP_NOTEOFF 1
#endif

/* Chord-quantize grid precision divisor (e.g. 1, 2, 4).
   Higher values produce coarser beat subdivisions. */
#ifndef SRA_CHORD_GRID_DIVISOR
#define SRA_CHORD_GRID_DIVISOR 2
#endif

/* Velocity scaling percentages for notes retriggered on a chord change. */
#ifndef SRA_RETRIGGER_ACC_PCT
#define SRA_RETRIGGER_ACC_PCT     60
#endif
#ifndef SRA_RETRIGGER_ACCBASS_PCT
#define SRA_RETRIGGER_ACCBASS_PCT 80
#endif

/* Minimum MIDI velocity (0-127) floor for retriggered notes. */
#ifndef SRA_RETRIGGER_ACC_MIN_VEL
#define SRA_RETRIGGER_ACC_MIN_VEL     35
#endif
#ifndef SRA_RETRIGGER_ACCBASS_MIN_VEL
#define SRA_RETRIGGER_ACCBASS_MIN_VEL 45
#endif

/* 1 = allocate SraStyleBackup so failed style loads restore the previous
   style; 0 = skip backup allocation and clear/stop the style on load failure. */
#ifndef SRA_STYLE_LOAD_BACKUP
#define SRA_STYLE_LOAD_BACKUP 1
#endif
#define MAXVOICE   64
/* Holds up to 18 sections x 3 chords simultaneously when a format B
   style is loaded (3x the previous 6-section single-group buffer). */
#define STYLESIZE  528000

/* Chord kinds (Major/minor/7th), physical sections (up to 18 for
   format B, 6 for format A), and the largest number of bars any one
   section may hold - the IL/ML/EL limit.  Raised from 8 to 16 and then
   to 24 on 2026-11-27; every style array below is dimensioned by
   MAXBARS, so the range checks in sracore_style.c are the only other
   places that need to agree with it.

   MAXBEATS is the largest beats-per-bar value accepted.  Format A's own
   file format only ever used {2,3,4,6}, but `beat` is used only to
   subdivide a bar (see fadeout window and sra_set_clock()), so raised
   to 18 to support odd meters (9/8, 7/8, 5/8, 7/16, 18/4, etc.). */
#define MAXKIND    3
#define MAXSESSION 18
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
#define MIDI_CC_SRA_GCV     110u
#define MIDI_CC_SRA_NTR     111u
#define MIDI_CC_SRA_HIGHKEY 112u

#define SRA_GCV_OFF       0  /* 0..42:   non-sustained */
#define SRA_GCV_HOLD      1  /* 43..84:  sustained, hold matching actual pitch */
#define SRA_GCV_RETRIGGER 2  /* 85..127: sustained, retrigger on chord change */

#define SRA_NTR_ROOT_TRANS 0 /* 0..42:   transpose with root + high_key */
#define SRA_NTR_ROOT_FIXED 1 /* 43..84:  keep register (nearest octave, ignore high_key) */
#define SRA_NTR_GUITAR     2 /* 85..127: guitar track (currently plays as Root Fixed) */

#define SRA_HIGHKEY_DEFAULT 0xFF /* unset / >= 12: use SRA default (7 ACC, 3 ACCBASS) */

static inline SRABYTE sra_decode_gcv(SRABYTE val) {
    if (val < 43) return SRA_GCV_OFF;
    if (val < 85) return SRA_GCV_HOLD;
    return SRA_GCV_RETRIGGER;
}

static inline SRABYTE sra_decode_ntr(SRABYTE val) {
    if (val < 43) return SRA_NTR_ROOT_TRANS;
    if (val < 85) return SRA_NTR_ROOT_FIXED;
    return SRA_NTR_GUITAR;
}

static inline SRABYTE sra_decode_highkey(SRABYTE val) {
    return (val < 12) ? val : (SRABYTE)SRA_HIGHKEY_DEFAULT;
}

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

/* The 18 slots follow the "SRA 節奏格式" skeleton:

     slots  0- 5  IntroA  MainA   FillInA MainB   FillInB EndingA (group 1)
     slots  6-11  IntroB  MainC   FillInC MainD   FillInD EndingB (group 2)
     slots 12-17  IntroC  EndingC IntroD  EndingD FillInE Break   (group 3-6)

   In format B all 18 slots are loaded into sty_ptr[][0..17][] in their
   group-by-group file order (each group x 3 chords).  Format A only
   uses slots 0-5.

   SRA_B_GROUP selects which 6-slot group is mapped into the engine's
   active 0-5 logical sessions (session_map[0..5]) by default after
   loading a format B style. */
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
    SRABYTE session_bars[MAXSESSION];
    SRABYTE session_map[6];
    long    sty_ptr[MAXKIND][MAXSESSION][MAXBARS];
    SRABYTE sty_session_init[MAXKIND][MAXSESSION][MAXBARS][16][3];
    SRABYTE sty_session_note[MAXKIND][MAXSESSION][MAXBARS][MAXVOICE / 2][3];
    SRABYTE style_buf[STYLESIZE];
    SraStyleFormat style_format;
    SRABYTE gcv[16];
    SRABYTE ntr[16];
    SRABYTE high_key[16];
    SRABYTE acc_center[16];
    SRABYTE acc_span[16];
} SraStyleBackup;

/* ------------------------------------------------------------------ */
/* Full engine state struct                                              */
/* ------------------------------------------------------------------ */
struct SraCore {
    /* MIDI channel routing */
    int  key_ch;
    int  offset, offset2, offset3, offset4;
    int  split_point;

    /* Key tracking for chord detection */
    SRABYTE key_on[5][2];   /* [slot][0=note, 1=velocity], sorted ascending by note */
    SRABYTE key_off[5];     /* notes to silence on chord change */
    int     key_on_count;
    int     key_off_count;
    int     key_change;
    int     last_chord_grid; /* last bar-grid index where key_change ran (-1 = none) */

    /* MIDI output ring buffer (also used for chord read-back, see sracore.c) */
    SRABYTE queue[MAXQUEUE];
    int     que_h;          /* consumer head */
    int     que_t;          /* producer tail */
    int     que_lock;

#if SRA_DEDUP_PC_PB_CC
    /* Last transmitted PC (0..127), PB (0..16383), and CC (0..127) per
       channel; -1 = unsent */
    signed char out_last_pc[16];
    int         out_last_pb[16];
    signed char out_last_cc[16][128];
#endif

#if SRA_DEDUP_NOTEOFF
    /* Nonzero while (channel, note) is sounding; cleared on NoteOff */
    unsigned char out_note_on[16][128];
#endif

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
    long chord_grids;   /* chord-quantize grids per bar, from sra_set_clock */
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
    int     current_beat;   /* 1..beat during playback, 0 when stopped */
    char    beat_str[MAXSESSION + 1]; /* "@..", ".@.", etc., or "" */

    /* Chord state */
    SRABYTE          chord_change;
    SRABYTE          chord_c;          /* chord is sounding */
    SRABYTE          chordd;           /* chord root 0-11 */
    SRABYTE          chord_k;          /* kind: 0=major 1=minor 2=other */
    SRABYTE          active_chord_k;   /* kind currently walked by sty_index */
    const signed char *chord_v;        /* voicing offset table [12] */
    SRABYTE          bass;             /* bass note 0-11 */
    SRABYTE          bass_o;           /* tracked bass MIDI note */
    SRABYTE          on_bass;          /* 1 = slash bass enabled, 0 = root only */
    int              bass_lock;

    /* Part on/off flags */
    SRABYTE mbass_vf, acc_vf, acc_bass_vf, drum_vf;

    /* Transport / arrangement flags */
    SRABYTE clock_f, var_f, sync_f, start_f, fill_f, fill_switch;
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
    SRABYTE session_bars[MAXSESSION];   /* bars per physical slot (0 = absent) */
    SRABYTE session_map[6];             /* logical session 0..5 -> slot 0..17 */
    int     pending_main_slot;          /* -1 = none, 0..17 = apply at next bar */
    int     pending_ending_slot;        /* -1 = none, 0..17 = apply at next bar */
    int     pending_ie_level;           /* 0..3 (A..D) last Intro/Ending press */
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
    SRABYTE ntr[16];        /* SRA_NTR_ROOT_TRANS / FIXED / GUITAR */
    SRABYTE high_key[16];   /* 0..11 (C..B) or SRA_HIGHKEY_DEFAULT */
    SRABYTE acc_center[16]; /* mean NoteOn pitch per channel in loaded style */
    SRABYTE acc_span[16];   /* max - min NoteOn pitch per channel (0xFF=none) */

    /* Style rollback (NULL if the snapshot could not be allocated) */
    SraStyleBackup *backup;
    int             backup_valid;   /* a loaded style is held in *backup */
    int             style_loaded;   /* 1 once a valid style has been loaded */

    /* External MIDI-IN / MIDI-CTRL command mappings loaded from ctrl.cfg */
    struct SraMidiCmdRule {
        SRABYTE type;     /* 0=none, 1=NoteOn, 2=NoteOff, 3=CC */
        SRABYTE channel;  /* 0..15 (Ch1..Ch16) */
        SRABYTE number;   /* 0..127 (note pitch or CC number) */
        int     cc_value; /* -1 = any value (capture data2), 0..127 = exact match */
    } midiin_cmds[SRA_CMD_COUNT],
      ctrl_cmds[SRA_CMD_COUNT];
    SRABYTE midiin_cc_val[SRA_CMD_COUNT]; /* CC value (0..127) per cmd */
    SRABYTE last_midiin_cc_val;           /* most recent matched CC value */
    int     cmd_tempo_arg;                /* target BPM for SRA_CMD_SET_TEMPO */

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
void sra_update_beat_str(SraCore *sra);

/* Record an error code and notify the host.  Returns normally — callers
   must handle the failure themselves (the engine never exits). */
void sra_do_error(SraCore *sra, int code);

/* Record a shutdown request from the keyboard and notify the host. */
void sra_request_quit(SraCore *sra);

/* sracore_chord.c */
void sra_chord_off(SraCore *sra);
void sra_chord_on(SraCore *sra);
void sra_set_chord(SraCore *sra, SRABYTE root, ChordTypeId type);
void sra_refresh_on_bass(SraCore *sra);
void sra_check_key_on(SraCore *sra);
void sra_check_key_off(SraCore *sra);
void sra_check_chord(SraCore *sra, int vel);
void sra_make_chord(SraCore *sra);
int  sra_comp_chord(SraCore *sra, int n,
                    SRABYTE a, SRABYTE b, SRABYTE c, SRABYTE d, SRABYTE e);
void sra_set_note_name(char *buf, SRABYTE note);

/* sracore_engine.c */
/* Common per-beat accent percentage tables (100 = strong downbeat) */
extern const SRABYTE SRA_BEAT_STRENGTH_2[2];
extern const SRABYTE SRA_BEAT_STRENGTH_3[3];
extern const SRABYTE SRA_BEAT_STRENGTH_4[4];
extern const SRABYTE SRA_BEAT_STRENGTH_6[6];
SRABYTE sra_beat_strength_pct(int beats_per_bar, int beat_index);

/* sracore_style.c */
void sra_set_clock(SraCore *sra);
int  sra_load_style(SraCore *sra, int style_num);
int  sra_load_style_memory(SraCore *sra, const void *data, size_t len,
                           SraStyleSource src_type);
int  sra_is_sustained(const SraCore *sra, SRABYTE status_or_channel);
int  sra_is_hold_sustained(const SraCore *sra, SRABYTE status_or_channel);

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
#define SRA_MIDIIN_NONE    0
#define SRA_MIDIIN_NOTEON  1
#define SRA_MIDIIN_NOTEOFF 2
#define SRA_MIDIIN_CC      3

void sra_step(SraCore *sra);
void sra_dump_sty(SraCore *sra);
void sra_count_note(SraCore *sra);
void sra_check_com(SraCore *sra);
int  sra_exec_command(SraCore *sra, SraCommand cmd);
int  sra_exec_command_by_name(SraCore *sra, const char *name);
const char *sra_command_name(SraCommand cmd);
int  sra_load_ctrl_cfg(SraCore *sra, const char *path);
int  sra_check_midiin_cmd(SraCore *sra, SRABYTE raw_status,
                          SRABYTE data1, SRABYTE data2);
int  sra_check_ctrl_cmd(SraCore *sra, SRABYTE raw_status,
                        SRABYTE data1, SRABYTE data2);

#endif /* SRACORE_PRIVATE_H */
