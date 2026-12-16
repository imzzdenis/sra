/* sracore_engine.c — real-time step, style playback, transport commands */

#include "sracore_private.h"
#include <ctype.h>

/* ------------------------------------------------------------------ */
/* CountNote: re-apply voices for the current session position          */
/* ------------------------------------------------------------------ */

/* Scale retriggered NoteOn velocity on a chord change using the beat
   strength table, adding the ACC/ACCBASS correction attenuation only
   when the trigger lands off-beat (sub_grid != 0). */
static SRABYTE retrigger_scaled_vel(const SraCore *sra, SRABYTE status, SRABYTE orig_vel) {
    int beats, grid, beat_index, sub_grid;
    long total_grids, grids_per_beat;
    SRABYTE ch, beat_pct;
    int base_pct, min_vel, floor_vel, vel;

    if (!sra->key_change || orig_vel == 0) return orig_vel;

    ch = (SRABYTE)(status & 0x0f);
    if (ch == ACCBASS) {
        base_pct = SRA_RETRIGGER_ACCBASS_PCT;
        min_vel  = SRA_RETRIGGER_ACCBASS_MIN_VEL;
    } else {
        base_pct = SRA_RETRIGGER_ACC_PCT;
        min_vel  = SRA_RETRIGGER_ACC_MIN_VEL;
    }

    beats = (sra->beat > 0) ? (int)sra->beat : 4;
    total_grids = (sra->chord_grids > 0) ? sra->chord_grids : 48L;
    grids_per_beat = total_grids / beats;
    if (grids_per_beat < 1) grids_per_beat = 1;

    grid = (sra->last_chord_grid >= 0) ? sra->last_chord_grid : 0;
    beat_index = grid / (int)grids_per_beat;
    sub_grid   = grid % (int)grids_per_beat;
    beat_pct   = sra_beat_strength_pct(beats, beat_index);

    if (sub_grid == 0) {
        /* On-beat chord change: beat accent only. */
        vel = ((int)orig_vel * (int)beat_pct) / 100;
    } else {
        /* Off-beat / correction chord change: attenuate + beat accent. */
        vel = ((int)orig_vel * base_pct * (int)beat_pct) / 10000;
    }

    floor_vel = ((int)orig_vel < min_vel) ? (int)orig_vel : min_vel;
    if (vel < floor_vel) vel = floor_vel;
    if (vel > 127) vel = 127;
    return (SRABYTE)vel;
}

static SRABYTE transpose_acc_note(const SraCore *sra, SRABYTE ch, SRABYTE d) {
    d += sra->chord_v[d % 12];
    if (sra->ntr[ch] == SRA_NTR_ROOT_FIXED) {
        if (sra->acc_span[ch] < 12) {
            /* Narrow track (< 1 octave): fold per-note into center +- 6
               for smooth voice-leading without octave collisions. */
            int c = (int)sra->acc_center[ch];
            int x = (int)d + (int)sra->chordd;
            if (x > c + 6) x -= 12;
            if (x < c - 6) x += 12;
            if (x < 0)     x += 12;
            if (x > 127)   x -= 12;
            d = (SRABYTE)x;
        } else {
            /* Wide track (> 1 octave): parallel shift in [-5, +6]. */
            int shift = (int)sra->chordd;
            if (shift > 6) shift -= 12;
            d = (SRABYTE)((int)d + shift);
        }
    } else if (sra->ntr[ch] == SRA_NTR_GUITAR) {
        /* Guitar open-voicing track: always shift parallel in [-5, +6]. */
        int shift = (int)sra->chordd;
        if (shift > 6) shift -= 12;
        d = (SRABYTE)((int)d + shift);
    } else {
        int hk = (sra->high_key[ch] < 12) ? (int)sra->high_key[ch] : 7;
        d += sra->chordd;
        if ((int)sra->chordd > hk) d -= 12;
    }
    return d;
}

static SRABYTE transpose_bass_note(const SraCore *sra, SRABYTE d) {
    if (sra->chordd == sra->bass) {
        if (d % 12 != 0) d += sra->chord_v[d % 12];
        if (sra->ntr[ACCBASS] == SRA_NTR_ROOT_FIXED ||
            sra->ntr[ACCBASS] == SRA_NTR_GUITAR) {
            int shift = (int)sra->chordd;
            if (shift > 6) shift -= 12;
            d = (SRABYTE)((int)d + shift);
        } else {
            int hk = (sra->high_key[ACCBASS] < 12)
                   ? (int)sra->high_key[ACCBASS] : 3;
            d += sra->chordd;
            if ((int)sra->chordd > hk) d -= 12;
        }
    } else {
        d = sra->bass + 24;
    }
    if (d < 28) d += 12;
    return d;
}

void sra_count_note(SraCore *sra) {
    int     i, j;
    int     note_msg;
    SRABYTE c, d, e;
    SRABYTE *buf  = sra->style_buf;
    int      kind = (int)sra->chord_k;
    int      sess = (int)sra->session_map[sra->session];
    int      stime= (int)sra->session_time;
    SRABYTE  old_voice[MAXVOICE][3];
    SRABYTE  hold_old[MAXVOICE];
    SRABYTE  hold_new[MAXVOICE];

    memcpy(old_voice, sra->voice, sizeof(old_voice));
    memset(hold_old, 0, sizeof(hold_old));
    memset(hold_new, 0, sizeof(hold_new));
    for (i = 0; i < MAXVOICE; i++) sra->voice[i][0] = 0x00;
    sra->voice_count = 0;
    if (sra->key_change) sra->bass_lock = 0;

    if (stime >= 1) {
        /* Apply program-change initialisers from the previous measure */
        for (i = 0; i < 16; i++) {
            if (sra->sty_session_init[kind][sess][stime-1][i][0]) {
                sra->prog_t[i][0] = sra->sty_session_init[kind][sess][stime-1][i][0];
                sra->prog_t[i][1] = sra->sty_session_init[kind][sess][stime-1][i][1];
                sra->prog_t[i][2] = sra->sty_session_init[kind][sess][stime-1][i][2];
                sra_prog_change(sra, (SRABYTE)(i & 0x0f));
            }
        }
        /* Re-play notes from the previous measure's voice snapshot */
        for (i = 0; sra->sty_session_note[kind][sess][stime-1][i][0]; i++) {
            c = sra->sty_session_note[kind][sess][stime-1][i][0];
            d = sra->sty_session_note[kind][sess][stime-1][i][1];
            e = sra->sty_session_note[kind][sess][stime-1][i][2];
            /* Every entry in this snapshot was put there by
               sra_make_session_note(), which only records channels that
               were sustained at the time - so for format A this is the
               same ACC3/ACC4 test as before, and for format B it asks
               the GCV state carried over from the measure the snapshot
               was taken in. */
            if (sra_is_sustained(sra, c)) {
                e = (SRABYTE)(e * sra->acc_vf * sra->chord_c);
                d = transpose_acc_note(sra, (SRABYTE)(c & 0x0f), d);
            }
            sra_inc_voice(sra, c, d, e);
        }
    }

    /* Replay style events up to the current tick position */
    sra->b_time  = 0;
    sra->sty_index = -1;
    sra->active_chord_k = sra->chord_k;

    while (sra->b_time < sra->a_time) {
        long base = sra->sty_ptr[kind][sess][stime];
        c = buf[base + (++sra->sty_index)];
        if (c >= 0x80) {
            if (c == (SRABYTE)0xff) {
                /* End-of-buffer sentinel reached before t_time (e.g. a final
                   segment shorter than t_time): stop reading events for this
                   bar and let sra_step() finish the bar and transition. */
                sra->b_time = sra->t_time;
                break;
            }
            sra->last_sty_msg = c;
            d = buf[base + (++sra->sty_index)];
        } else {
            d = c; c = sra->last_sty_msg;
        }

        if (sra->last_sty_msg <= (SRABYTE)0xbf ||
            sra->last_sty_msg >= (SRABYTE)0xe0) {
            e = buf[base + (++sra->sty_index)];
            /* A real Note Off (0x8n) and a Note On with velocity 0
               (0x9n) are the same musical event, but only the latter
               used to reach the voicing block below - so a Note Off
               was emitted with its note number UNTRANSPOSED while the
               matching Note On had been transposed to the current
               chord, leaving the sounding note stuck, and
               sra_dec_voice() was never called so the voice table
               filled with duplicates until sra_inc_voice() silently
               dropped new notes.  SRA format A styles never hit this
               (they encode every note off as 0x9n velocity 0), but
               stl2mid / sty2mid write real 0x8n Note Offs, so every
               format B style did.  Normalising to 0x9n velocity 0
               here - in a LOCAL copy, never in sra->last_sty_msg,
               which must keep the original status for running-status
               decoding of the events that follow. */
            if ((sra->last_sty_msg & 0xf0) == 0x80) {
                c = (SRABYTE)(0x90 | (c & 0x0f));
                e = 0;
                note_msg = 1;
            } else {
                note_msg = ((sra->last_sty_msg & 0xf0) == 0x90);
            }
            if (note_msg) {
                SRABYTE ch = (SRABYTE)(c & 0x0f);
                if (sra_is_sustained(sra, ch)) {
                    e = (SRABYTE)(e * sra->acc_vf * sra->chord_c);
                    d = transpose_acc_note(sra, ch, d);
                } else if (ch == ACCBASS) {
                    e = (SRABYTE)(e * sra->acc_bass_vf * sra->chord_c);
                    d = transpose_bass_note(sra, d);
                } else {
                    e = 0;
                }
                if (e) sra_inc_voice(sra, c, d, e);
                else   sra_dec_voice(sra, c, d);
            } else if ((c & 0xb0) == 0xb0) {
                if      (d == 0)  sra->prog_t[c & 0x0f][0] = e;
                else if (d == 32) sra->prog_t[c & 0x0f][1] = e;
                else if (d == MIDI_CC_SRA_GCV)
                    sra->gcv[c & 0x0f] = sra_decode_gcv(e);
                else if (d == MIDI_CC_SRA_NTR)
                    sra->ntr[c & 0x0f] = sra_decode_ntr(e);
                else if (d == MIDI_CC_SRA_HIGHKEY)
                    sra->high_key[c & 0x0f] = sra_decode_highkey(e);
            }
        } else if ((c & 0xc0) == 0xc0) {
            sra->prog_t[c & 0x0f][2] = d;
            sra_prog_change(sra, c & 0x0f);
        }

        /* Read delta time */
        c = buf[base + (++sra->sty_index)];
        i = (c >= 0x80) ? (int)(c - 128) * 128 +
                          buf[base + (++sra->sty_index)] : (int)c;
        sra->b_time += (long)i;

        if (sra->key_change) sra->bass_lock = 0;
    }

    /* Fix bass voice: redirect to actual bass note */
    for (i = j = 0; j < sra->voice_count; i++) {
        if (sra->bass_lock == 0 && (sra->voice[i][0] & 0x0f) == ACCBASS) {
            sra->bass_o    = sra->voice[i][1];
            sra->voice[i][1] = sra->bass + 24;
            if (sra->voice[i][1] < 28) sra->voice[i][1] += 12;
            sra->bass_lock = 1;
        }
        if (sra->voice[i][0] != 0x00) j++;
    }

    /* Hold common actual pitches for channels in SRA_GCV_HOLD mode. */
    for (i = 0; i < MAXVOICE; i++) {
        if (old_voice[i][0] == 0x00) continue;
        if (!sra_is_hold_sustained(sra, old_voice[i][0])) continue;
        for (j = 0; j < MAXVOICE; j++) {
            if (!hold_new[j] &&
                sra->voice[j][0] == old_voice[i][0] &&
                sra->voice[j][1] == old_voice[i][1]) {
                hold_old[i] = 1;
                hold_new[j] = 1;
                break;
            }
        }
    }

    /* Send NoteOff for all unheld old voices before any new NoteOn. */
    for (i = 0; i < MAXVOICE; i++) {
        if (old_voice[i][0] != 0x00 && !hold_old[i]) {
            sra_append(sra, old_voice[i][0]);
            sra_append(sra, old_voice[i][1]);
            sra_append(sra, 0x00);
        }
    }

    /* Send NoteOn for all unheld new voices. */
    for (j = 0; j < MAXVOICE; j++) {
        if (sra->voice[j][0] != 0x00 && !hold_new[j]) {
            SRABYTE vel = retrigger_scaled_vel(sra, sra->voice[j][0], sra->voice[j][2]);
            sra_append(sra, sra->voice[j][0]);
            sra_append(sra, sra->voice[j][1]);
            sra_append(sra, vel);
        }
    }
}

/* ------------------------------------------------------------------ */
/* DumpSty: play all style events at the current tick                   */
/* ------------------------------------------------------------------ */

void sra_dump_sty(SraCore *sra) {
    int     note_msg;
    SRABYTE c, d, e;
    SRABYTE *buf  = sra->style_buf;
    int      kind = (int)sra->active_chord_k;
    int      sess = (int)sra->session_map[sra->session];
    int      stime= (int)sra->session_time;
    int      i;

    while (sra->a_time == sra->b_time) {
        long base = sra->sty_ptr[kind][sess][stime];
        c = buf[base + (++sra->sty_index)];
        if (c >= 0x80) {
            if (c == (SRABYTE)0xff) {
                /* End-of-buffer sentinel reached before t_time: finish the
                   remaining ticks of this bar and let sra_step() handle the
                   session transition (or stop, if Ending). */
                sra->b_time = sra->t_time;
                return;
            }
            sra->last_sty_msg = c;
            d = buf[base + (++sra->sty_index)];
        } else {
            d = c; c = sra->last_sty_msg;
        }

        if (sra->last_sty_msg <= (SRABYTE)0xbf ||
            sra->last_sty_msg >= (SRABYTE)0xe0) {
            e = buf[base + (++sra->sty_index)];
            /* A real Note Off (0x8n) and a Note On with velocity 0
               (0x9n) are the same musical event, but only the latter
               used to reach the voicing block below - so a Note Off
               was emitted with its note number UNTRANSPOSED while the
               matching Note On had been transposed to the current
               chord, leaving the sounding note stuck, and
               sra_dec_voice() was never called so the voice table
               filled with duplicates until sra_inc_voice() silently
               dropped new notes.  SRA format A styles never hit this
               (they encode every note off as 0x9n velocity 0), but
               stl2mid / sty2mid write real 0x8n Note Offs, so every
               format B style did.  Normalising to 0x9n velocity 0
               here - in a LOCAL copy, never in sra->last_sty_msg,
               which must keep the original status for running-status
               decoding of the events that follow. */
            if ((sra->last_sty_msg & 0xf0) == 0x80) {
                c = (SRABYTE)(0x90 | (c & 0x0f));
                e = 0;
                note_msg = 1;
            } else {
                note_msg = ((sra->last_sty_msg & 0xf0) == 0x90);
            }
            if (note_msg) {
                SRABYTE ch = (SRABYTE)(c & 0x0f);
                if (ch==ACC1||ch==ACC2||ch==ACC3||
                    ch==ACC4||ch==ACC5||ch==ACC6) {
                    e = (SRABYTE)(e * sra->acc_vf * sra->chord_c);
                    d = transpose_acc_note(sra, ch, d);
                } else if (ch == ACCBASS) {
                    e = (SRABYTE)(e * sra->acc_bass_vf * sra->chord_c);
                    d = transpose_bass_note(sra, d);
                    if (sra->bass_lock == 0 && e) {
                        sra->bass_o = d;
                        d = sra->bass + 24;
                        if (d < 28) d += 12;
                        sra->bass_lock = 1;
                    } else if (sra->bass_lock == 1 && !e && d == sra->bass_o) {
                        d = sra->bass + 24;
                        if (d < 28) d += 12;
                        sra->bass_lock = -1;
                    }
                } else {
                    e = (SRABYTE)(e * sra->drum_vf);
                }
                /* Percussion is one-shot: no note-off tracking. */
                if (ch != DRUM && ch != SUBDRUM) {
                    if (e) sra_inc_voice(sra, c, d, e);
                    else   sra_dec_voice(sra, c, d);
                }
            }
            if ((c & 0xb0) == 0xb0) {
                if      (d == 0)  sra->prog_t[c & 0x0f][0] = e;
                else if (d == 32) sra->prog_t[c & 0x0f][1] = e;
                else if (d == MIDI_CC_SRA_GCV) {
                    /* The GCV marker is consumed here, not forwarded:
                       it is an SRA-private attribute of the style, not
                       something a sound module should ever see.  (It is
                       harmless either way - 110 is undefined in
                       GM/GS/XG - but forwarding it served no purpose.)
                       Tracked for both formats; only format B actually
                       consults it, and a format A style never contains
                       one. */
                    sra->gcv[c & 0x0f] = sra_decode_gcv(e);
                } else if (d == MIDI_CC_SRA_NTR) {
                    sra->ntr[c & 0x0f] = sra_decode_ntr(e);
                } else if (d == MIDI_CC_SRA_HIGHKEY) {
                    sra->high_key[c & 0x0f] = sra_decode_highkey(e);
                }
                else if (d == 0x0b) {
                    /* Fade Out drives Expression (CC 11) itself.  The
                       converters refresh CC 11 at every bar head (see
                       SRA1_REFRESH_EXPRESSION_PER_BAR), which would snap
                       the volume back to full once per bar in the middle
                       of a fade - so while a fade is running the style's
                       own CC 11 is dropped rather than forwarded, and
                       expr[] is left alone so the fade keeps scaling the
                       levels it started from.  Outside a fade it is both
                       forwarded and remembered, because that remembered
                       level is what the NEXT fade scales down from.

                       The test is `< 0`, not `<= 0`: fadeout_f settles
                       at 0 once the fade has run to silence and stays
                       there until Fade Out is pressed again to restore
                       (see sra_check_com()'s CMD_FADEOUT).  Letting the
                       style's per-bar CC 11 refresh through at 0 would
                       bring the whole arrangement straight back up to
                       full volume one bar after it finished fading. */
                    if (sra->fadeout_f < 0) {
                        sra->expr[c & 0x0f] = e;
                        sra_append(sra, c); sra_append(sra, d); sra_append(sra, e);
                    }
                }
                else { sra_append(sra, c); sra_append(sra, d); sra_append(sra, e); }
            } else {
                sra_append(sra, c); sra_append(sra, d); sra_append(sra, e);
            }
        } else {
            if ((c & 0xc0) == 0xc0) {
                sra->prog_t[c & 0x0f][2] = d;
                sra_prog_change(sra, c & 0x0f);
            } else {
                sra_append(sra, c); sra_append(sra, d);
            }
        }

        /* Read next delta time */
        c = buf[sra->sty_ptr[kind][sess][stime] + (++sra->sty_index)];
        i = (c >= 0x80) ? (int)(c - 128) * 128 +
                          buf[sra->sty_ptr[kind][sess][stime] + (++sra->sty_index)]
                        : (int)c;
        sra->b_time += (long)i;
    }
}

/* ------------------------------------------------------------------ */
/* Command execution and name lookup                                    */
/* ------------------------------------------------------------------ */

static const char *const SRA_CMD_CANONICAL[SRA_CMD_COUNT] = {
    "START",
    "STOP",
    "SYNC_START",
    "INTRO_ENDING_A",
    "INTRO_ENDING_B",
    "INTRO_ENDING_C",
    "INTRO_ENDING_D",
    "BREAK",
    "FILL_A",
    "FILL_B",
    "FILL_C",
    "FILL_D",
    "MAIN_A",
    "MAIN_B",
    "MAIN_C",
    "MAIN_D",
    "FADEOUT",
    "TEMPO_UP",
    "TEMPO_DOWN",
    "CHORD_MODE",
    "TOGGLE_MBASS",
    "TOGGLE_ACC",
    "TOGGLE_ACCBASS",
    "TOGGLE_DRUM",
    "TOGGLE_CLOCK",
    "TOGGLE_FILL_SWITCH",
    "RESET",
    "OCTAVE_SHIFT",
    "LOWER_OCTAVE_SHIFT",
    "TRANSPOSE_UP",
    "TRANSPOSE_DOWN",
    "PATCH_UP",
    "PATCH_DOWN",
    "SET_TEMPO",
    "FUNC_MODE_ON",
    "FUNC_MODE_OFF",
    "QUIT",
    "TOGGLE_ON_BASS"
};

typedef struct {
    const char *name;
    SraCommand  cmd;
} SraCmdAlias;

static const SraCmdAlias SRA_CMD_ALIASES[] = {
    { "START",              SRA_CMD_START },
    { "START_STOP",         SRA_CMD_START },
    { "STOP",               SRA_CMD_STOP },
    { "SYNC_START",         SRA_CMD_SYNC_START },
    { "SYNC",               SRA_CMD_SYNC_START },
    { "INTRO_ENDING_A",     SRA_CMD_INTRO_ENDING_A },
    { "INTRO_ENDING_B",     SRA_CMD_INTRO_ENDING_B },
    { "INTRO_ENDING_C",     SRA_CMD_INTRO_ENDING_C },
    { "INTRO_ENDING_D",     SRA_CMD_INTRO_ENDING_D },
    { "INTRO_ENDING",       SRA_CMD_INTRO_ENDING_B },
    { "INTRO",              SRA_CMD_INTRO_ENDING_B },
    { "ENDING",             SRA_CMD_INTRO_ENDING_B },
    { "IE",                 SRA_CMD_INTRO_ENDING_B },
    { "BREAK",              SRA_CMD_BREAK },
    { "FILL_IN",            SRA_CMD_BREAK },
    { "FILLIN",             SRA_CMD_BREAK },
    { "FILL",               SRA_CMD_BREAK },
    { "FILL_A",             SRA_CMD_FILL_A },
    { "FILLIN_A",           SRA_CMD_FILL_A },
    { "FILL_B",             SRA_CMD_FILL_B },
    { "FILLIN_B",           SRA_CMD_FILL_B },
    { "FILL_C",             SRA_CMD_FILL_C },
    { "FILLIN_C",           SRA_CMD_FILL_C },
    { "FILL_VARIATION",     SRA_CMD_FILL_C },
    { "FILL_TO_VARIATION",  SRA_CMD_FILL_C },
    { "FILL_VAR",           SRA_CMD_FILL_C },
    { "FILL_D",             SRA_CMD_FILL_D },
    { "FILLIN_D",           SRA_CMD_FILL_D },
    { "FILL_ORIGINAL",      SRA_CMD_FILL_D },
    { "FILL_TO_ORIGINAL",   SRA_CMD_FILL_D },
    { "FILL_ORIG",          SRA_CMD_FILL_D },
    { "MAIN_A",             SRA_CMD_MAIN_A },
    { "MAIN_B",             SRA_CMD_MAIN_B },
    { "MAIN_C",             SRA_CMD_MAIN_C },
    { "TO_ORIGINAL",        SRA_CMD_MAIN_C },
    { "ORIGINAL",           SRA_CMD_MAIN_C },
    { "VAR_A",              SRA_CMD_MAIN_C },
    { "MAIN_D",             SRA_CMD_MAIN_D },
    { "TO_VARIATION",       SRA_CMD_MAIN_D },
    { "VARIATION",          SRA_CMD_MAIN_D },
    { "VAR_B",              SRA_CMD_MAIN_D },
    { "FADEOUT",            SRA_CMD_FADEOUT },
    { "FADE_OUT",           SRA_CMD_FADEOUT },
    { "TEMPO_UP",           SRA_CMD_TEMPO_UP },
    { "TEMPO+",             SRA_CMD_TEMPO_UP },
    { "TEMPO_DOWN",         SRA_CMD_TEMPO_DOWN },
    { "TEMPO-",             SRA_CMD_TEMPO_DOWN },
    { "CHORD_MODE",         SRA_CMD_CHORD_MODE },
    { "CHANGE_MODE",        SRA_CMD_CHORD_MODE },
    { "TOGGLE_MBASS",       SRA_CMD_TOGGLE_MBASS },
    { "MBASS",              SRA_CMD_TOGGLE_MBASS },
    { "TOGGLE_ACC",         SRA_CMD_TOGGLE_ACC },
    { "ACC",                SRA_CMD_TOGGLE_ACC },
    { "TOGGLE_ACCBASS",     SRA_CMD_TOGGLE_ACCBASS },
    { "ACCBASS",            SRA_CMD_TOGGLE_ACCBASS },
    { "TOGGLE_DRUM",        SRA_CMD_TOGGLE_DRUM },
    { "DRUM",               SRA_CMD_TOGGLE_DRUM },
    { "TOGGLE_CLOCK",       SRA_CMD_TOGGLE_CLOCK },
    { "MIDI_CLOCK",         SRA_CMD_TOGGLE_CLOCK },
    { "TOGGLE_FILL_SWITCH", SRA_CMD_TOGGLE_FILL_SWITCH },
    { "FILL_SWITCH",        SRA_CMD_TOGGLE_FILL_SWITCH },
    { "RESET",              SRA_CMD_RESET },
    { "OCTAVE_SHIFT",       SRA_CMD_OCTAVE_SHIFT },
    { "LOWER_OCTAVE_SHIFT", SRA_CMD_LOWER_OCTAVE_SHIFT },
    { "TRANSPOSE_UP",       SRA_CMD_TRANSPOSE_UP },
    { "TRANSPOSE+",         SRA_CMD_TRANSPOSE_UP },
    { "TRANSPOSE_DOWN",     SRA_CMD_TRANSPOSE_DOWN },
    { "TRANSPOSE-",         SRA_CMD_TRANSPOSE_DOWN },
    { "PATCH_UP",           SRA_CMD_PATCH_UP },
    { "PATCH+",             SRA_CMD_PATCH_UP },
    { "PATCH_DOWN",         SRA_CMD_PATCH_DOWN },
    { "PATCH-",             SRA_CMD_PATCH_DOWN },
    { "SET_TEMPO",          SRA_CMD_SET_TEMPO },
    { "FUNC_MODE_ON",       SRA_CMD_FUNC_MODE_ON },
    { "FUNC_ON",            SRA_CMD_FUNC_MODE_ON },
    { "FUNC_MODE_OFF",      SRA_CMD_FUNC_MODE_OFF },
    { "FUNC_OFF",           SRA_CMD_FUNC_MODE_OFF },
    { "QUIT",               SRA_CMD_QUIT },
    { "TOGGLE_ON_BASS",     SRA_CMD_TOGGLE_ON_BASS },
    { "ON_BASS",            SRA_CMD_TOGGLE_ON_BASS }
};

/* Common meter accent tables (percentage of base velocity, 0-based beat index).
   Strong beat (beat 0) = 100%, secondary strong beat = 85%, weak beats = 60-70%. */
const SRABYTE SRA_BEAT_STRENGTH_2[2] = { 100, 70 };
const SRABYTE SRA_BEAT_STRENGTH_3[3] = { 100, 68, 62 };
const SRABYTE SRA_BEAT_STRENGTH_4[4] = { 100, 70, 85, 70 };
const SRABYTE SRA_BEAT_STRENGTH_6[6] = { 100, 65, 60, 85, 65, 60 };

SRABYTE sra_beat_strength_pct(int beats_per_bar, int beat_index) {
    if (beats_per_bar <= 0) return 100;
    beat_index %= beats_per_bar;
    if (beat_index < 0) beat_index += beats_per_bar;
    switch (beats_per_bar) {
    case 2: return SRA_BEAT_STRENGTH_2[beat_index];
    case 3: return SRA_BEAT_STRENGTH_3[beat_index];
    case 4: return SRA_BEAT_STRENGTH_4[beat_index];
    case 6: return SRA_BEAT_STRENGTH_6[beat_index];
    default:
        if (beat_index == 0) return 100;
        if ((beats_per_bar & 1) == 0 && beat_index == beats_per_bar / 2) return 85;
        return 70;
    }
}

static int sra_strieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int sra_strinprefix(const char *s, const char *prefix, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        if (!s[i]) return 0;
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i]))
            return 0;
    }
    return 1;
}

const char *sra_command_name(SraCommand cmd) {
    if ((int)cmd < 0 || cmd >= SRA_CMD_COUNT) return NULL;
    return SRA_CMD_CANONICAL[cmd];
}

static int sra_resolve_pair_slot(const SraCore *sra, int primary, int fallback) {
    if (sra->session_bars[primary] > 0) return primary;
    return fallback;
}

static int sra_resolve_ie_slot(const SraCore *sra, const int chain[4], int level) {
    int i;
    for (i = level; i > 0; i--) {
        if (sra->session_bars[chain[i]] > 0)
            return chain[i];
    }
    return chain[0];
}

static void sra_apply_main_slot(SraCore *sra, int slot, SRABYTE var) {
    sra->session_map[var ? 3 : 1] = (SRABYTE)slot;
    sra->ml = sra->session_bars[slot];
    if (sra->ml > 0 && sra->session_time >= sra->ml) sra->session_time = 0;
}

static void sra_select_main(SraCore *sra, int desired_slot, int fallback_slot, SRABYTE var) {
    int slot = sra_resolve_pair_slot(sra, desired_slot, fallback_slot);
    int target_sess = var ? 3 : 1;
    if (!sra->start_f) {
        sra_apply_main_slot(sra, slot, var);
        sra->pending_main_slot = -1;
    } else if (sra->session_map[target_sess] != (SRABYTE)slot) {
        /* Defer slot switch until next Main bar boundary so Intro,
           Ending, Fill-In, and the current bar finish intact. */
        sra->pending_main_slot = slot;
    } else {
        sra->pending_main_slot = -1;
    }
    sra->var_f = var;
}

static void sra_select_fill(SraCore *sra,
                            int desired_fill, int fallback_fill,
                            int desired_main, int fallback_main,
                            SRABYTE target_var) {
    int in_fill = (sra->start_f && (sra->session == 2 || sra->session == 4));
    if (sra->fill_switch) {
        sra_select_main(sra, desired_main, fallback_main, target_var);
        if (!in_fill) {
            int fslot = sra_resolve_pair_slot(sra, desired_fill, fallback_fill);
            sra->session_map[target_var ? 2 : 4] = (SRABYTE)fslot;
        }
    } else {
        /* Hold mode: keep current Main, only route active fill slot. */
        if (!in_fill) {
            int fslot = sra_resolve_pair_slot(sra, desired_fill, fallback_fill);
            sra->session_map[sra->var_f ? 2 : 4] = (SRABYTE)fslot;
        }
    }
    if (sra->start_f && !in_fill) sra->fill_f = 1;
}

static void sra_select_intro_ending(SraCore *sra, int level) {
    static const int INTRO_CHAIN[4]  = { 0, 6, 12, 14 }; /* A, B, C, D */
    static const int ENDING_CHAIN[4] = { 5, 11, 13, 15 }; /* A, B, C, D */
    int eslot = sra_resolve_ie_slot(sra, ENDING_CHAIN, level);
    if (!(sra->start_f && sra->session == 0)) {
        int islot = sra_resolve_ie_slot(sra, INTRO_CHAIN, level);
        sra->session_map[0] = (SRABYTE)islot;
        sra->il = sra->session_bars[islot];
    }
    if (sra->start_f) {
        sra->pending_main_slot = -1;
    }
    if (sra->start_f && sra->session == 5) {
        /* Already in Ending: queue a switch at next bar only when a
           different Ending slot is chosen (without overwriting
           session_map[5] mid-bar); re-pressing the same Ending is
           ignored so it finishes cleanly without restarting. */
        if ((SRABYTE)eslot != sra->session_map[5]) {
            sra->pending_ending_slot = eslot;
            sra->ief = 1;
        } else {
            sra->pending_ending_slot = -1;
        }
        return;
    }
    if (sra->start_f && sra->session >= 1 && sra->session <= 4 &&
        (sra->ief == 1 || sra->ief == 2) &&
        sra->pending_ie_level == level) {
        /* Playing Main or Fill-In and same A/B/C/D pressed again:
           toggle between queued Ending (1) and queued Intro (2). */
        if (sra->ief == 1 && sra->il > 0) {
            sra->ief = 2;
        } else {
            sra->session_map[5] = (SRABYTE)eslot;
            sra->el = sra->session_bars[eslot];
            sra->ief = 1;
        }
        sra->pending_ending_slot = -1;
        return;
    }
    sra->session_map[5] = (SRABYTE)eslot;
    sra->el = sra->session_bars[eslot];
    sra->pending_ending_slot = -1;
    sra->pending_ie_level = level;
    sra->ief = 1;
}

int sra_exec_command(SraCore *sra, SraCommand cmd) {
    if (!sra || (int)cmd < 0 || cmd >= SRA_CMD_COUNT) return 0;

    switch (cmd) {
    case SRA_CMD_START:
        if (sra->start_f) {
            sra_chord_off(sra);
            sra->key_on_count = 0;
            sra_lower_on(sra);
            sra_all_note_off(sra);
            if (sra->clock_f) sra_append(sra, 0xfc);
            sra->start_f = 0;
            sra->sync_f = sra->ief = sra->fill_f = 0;
            sra->pending_ie_level = -1;
            if (sra->pending_main_slot >= 0) {
                sra_apply_main_slot(sra, sra->pending_main_slot, sra->var_f);
                sra->pending_main_slot = -1;
            }
            if (sra->pending_ending_slot >= 0) {
                sra->session_map[5] = (SRABYTE)sra->pending_ending_slot;
                sra->el = sra->session_bars[sra->pending_ending_slot];
                sra->pending_ending_slot = -1;
            }
            if (sra->current_beat != 0) {
                sra->current_beat = 0;
                sra_update_beat_str(sra);
                if (sra->cb.on_beat) sra->cb.on_beat(sra, sra->cb.userdata);
            }
        } else {
            if (!sra->style_loaded) return 0;
            sra_reset(sra, 1);
            sra->sty_index = -1;
            sra->active_chord_k = sra->chord_k;
            sra->a_time = sra->b_time = 0;
            sra->session_time = 0;
            sra->clock3 = 0;
            sra->last_chord_grid = -1;
            if (!sra->ief) sra->session = 1 + (2 * sra->var_f);
            else           { sra->session = 0; sra_lower_off(sra); }
            if (sra->clock_f) sra_append(sra, 0xfa);
            sra->start_f = 1;
            sra->sync_f = sra->ief = sra->fill_f = 0;
            sra->pending_ie_level = -1;
        }
        return 1;
    case SRA_CMD_STOP:
        if (sra->start_f) return sra_exec_command(sra, SRA_CMD_START);
        return 1;
    case SRA_CMD_SYNC_START:
        if (!sra->start_f) {
            sra->sync_f = 1;
            sra_chord_off(sra);
        } else {
            /* While playing, SYNC clears the active chord (muting ACC/BASS
               and clearing the UI chord name) while rhythm/drums keep running. */
            sra_chord_off(sra);
            sra->key_on_count = 0;
            sra->chord_c = 0;
            strcpy(sra->chord_name, "");
            if (sra->cb.on_chord) sra->cb.on_chord(sra, sra->cb.userdata);
            sra_count_note(sra);
        }
        return 1;
    case SRA_CMD_INTRO_ENDING_A:
        sra_select_intro_ending(sra, 0);
        return 1;
    case SRA_CMD_INTRO_ENDING_B:
        sra_select_intro_ending(sra, 1);
        return 1;
    case SRA_CMD_INTRO_ENDING_C:
        sra_select_intro_ending(sra, 2);
        return 1;
    case SRA_CMD_INTRO_ENDING_D:
        sra_select_intro_ending(sra, 3);
        return 1;
    case SRA_CMD_BREAK:
        if (!(sra->start_f && (sra->session == 2 || sra->session == 4))) {
            if (sra->session_bars[17] > 0)
                sra->session_map[sra->var_f ? 2 : 4] = 17;
            if (sra->start_f) sra->fill_f = 1;
        }
        return 1;
    case SRA_CMD_FILL_A:
        sra_select_fill(sra, 2, 2, 3, 1, 1); /* FillInA -> MainB (fallback MainA) */
        return 1;
    case SRA_CMD_FILL_B:
        /* FillInB (fallback FillInA) -> MainC (if present, else MainA) */
        sra_select_fill(sra, 4, 2, 7, 1, 0);
        return 1;
    case SRA_CMD_FILL_C:
        /* FillInC (fallback FillInA) -> MainD (fallback MainB -> MainA) */
        sra_select_fill(sra, 8, 2, 9, (sra->session_bars[3] > 0 ? 3 : 1), 1);
        return 1;
    case SRA_CMD_FILL_D:
        /* FillInD (fallback FillInB -> FillInA) -> MainC (fallback MainA) */
        sra_select_fill(sra, 10, (sra->session_bars[4] > 0 ? 4 : 2), 7, 1, 0);
        return 1;
    case SRA_CMD_MAIN_A:
        sra_select_main(sra, 1, 1, 0);
        return 1;
    case SRA_CMD_MAIN_B:
        sra_select_main(sra, 3, 1, 1); /* MainB, fallback MainA */
        return 1;
    case SRA_CMD_MAIN_C:
        sra_select_main(sra, 7, 1, 0); /* MainC, fallback MainA */
        return 1;
    case SRA_CMD_MAIN_D:
        sra_select_main(sra, 9, (sra->session_bars[3] > 0 ? 3 : 1), 1); /* MainD, fallback MainB -> MainA */
        return 1;
    case SRA_CMD_FADEOUT:
        if (sra->fadeout_f == -1) sra->fadeout_f = 127;
        else                      sra->fadeout_f = -2;
        return 1;
    case SRA_CMD_TEMPO_UP:
        if (sra->tempo < 250) { sra->tempo++; sra_set_clock(sra); }
        return 1;
    case SRA_CMD_TEMPO_DOWN:
        if (sra->tempo > 20)  { sra->tempo--; sra_set_clock(sra); }
        return 1;
    case SRA_CMD_CHORD_MODE:
        if (sra->mode) { sra_chord_off(sra); sra->key_on_count = 0; }
        sra->mode = 1 - sra->mode;
        return 1;
    case SRA_CMD_TOGGLE_MBASS:
        sra->mbass_vf = 1 - sra->mbass_vf;
        return 1;
    case SRA_CMD_TOGGLE_ACC:
        sra->acc_vf = 1 - sra->acc_vf;
        return 1;
    case SRA_CMD_TOGGLE_ACCBASS:
        sra->acc_bass_vf = 1 - sra->acc_bass_vf;
        return 1;
    case SRA_CMD_TOGGLE_DRUM:
        sra->drum_vf = 1 - sra->drum_vf;
        return 1;
    case SRA_CMD_TOGGLE_CLOCK:
        sra->clock_f = 1 - sra->clock_f;
        return 1;
    case SRA_CMD_TOGGLE_FILL_SWITCH:
        sra->fill_switch = 1 - sra->fill_switch;
        return 1;
    case SRA_CMD_TOGGLE_ON_BASS:
        sra->on_bass = 1 - sra->on_bass;
        sra_refresh_on_bass(sra);
        return 1;
    case SRA_CMD_RESET:
        sra_reset(sra, 0);
        return 1;
    case SRA_CMD_OCTAVE_SHIFT:
        if (sra->offset3 == 12) { sra->offset3 = -12; sra->offset -= 24; }
        else                    { sra->offset3 += 12;  sra->offset += 12; }
        return 1;
    case SRA_CMD_LOWER_OCTAVE_SHIFT:
        sra->offset2 = (sra->offset2 == 12) ? -12 : sra->offset2 + 12;
        return 1;
    case SRA_CMD_TRANSPOSE_UP:
        if (sra->offset4 < 6) { sra->offset4++; sra->offset++; }
        return 1;
    case SRA_CMD_TRANSPOSE_DOWN:
        if (sra->offset4 > -6) { sra->offset4--; sra->offset--; }
        return 1;
    case SRA_CMD_PATCH_UP:
        if (sra->patch < 127) {
            sra->patch++;
            sra_append(sra, (SRABYTE)(0xc0 | sra->key_ch));
            sra_append(sra, sra->patch);
        }
        return 1;
    case SRA_CMD_PATCH_DOWN:
        if (sra->patch > 0) {
            sra->patch--;
            sra_append(sra, (SRABYTE)(0xc0 | sra->key_ch));
            sra_append(sra, sra->patch);
        }
        return 1;
    case SRA_CMD_SET_TEMPO: {
        int t = sra->cmd_tempo_arg;
        if (t < 20)  t = 20;
        if (t > 250) t = 250;
        sra->tempo = (SRABYTE)t;
        sra_set_clock(sra);
        return 1;
    }
    case SRA_CMD_FUNC_MODE_ON:
        sra->func = 1;
        return 1;
    case SRA_CMD_FUNC_MODE_OFF:
        sra->func = 0;
        return 1;
    case SRA_CMD_QUIT:
        sra_request_quit(sra);
        return 1;
    default:
        return 0;
    }
}

int sra_exec_command_by_name(SraCore *sra, const char *name) {
    size_t i;
    if (!sra || !name) return 0;

    while (*name && isspace((unsigned char)*name)) name++;
    if (!*name) return 0;

    /* Parameterised style load: "LOAD_STYLE <num>" or "STYLE <num>" */
    {
        const char *arg = NULL;
        if (sra_strinprefix(name, "LOAD_STYLE", 10) &&
            (name[10] == ' ' || name[10] == '\t' || name[10] == ':')) {
            arg = name + 11;
        } else if (sra_strinprefix(name, "STYLE", 5) &&
                   (name[5] == ' ' || name[5] == '\t' || name[5] == ':')) {
            arg = name + 6;
        }
        if (arg) {
            char *endp = NULL;
            long val;
            while (*arg && isspace((unsigned char)*arg)) arg++;
            if (!isdigit((unsigned char)*arg)) return 0;
            val = strtol(arg, &endp, 10);
            while (*endp && isspace((unsigned char)*endp)) endp++;
            if (*endp != '\0' || val < 0 || val > 127) return 0;
            return sra_load_style(sra, (int)val);
        }
    }

    /* Parameterised tempo set: "SET_TEMPO <bpm>" or "TEMPO <bpm>" */
    {
        const char *arg = NULL;
        if (sra_strinprefix(name, "SET_TEMPO", 9) &&
            (name[9] == ' ' || name[9] == '\t' || name[9] == ':')) {
            arg = name + 10;
        } else if (sra_strinprefix(name, "TEMPO", 5) &&
                   (name[5] == ' ' || name[5] == '\t' || name[5] == ':')) {
            arg = name + 6;
        }
        if (arg) {
            char *endp = NULL;
            long val;
            while (*arg && isspace((unsigned char)*arg)) arg++;
            if (!isdigit((unsigned char)*arg) && *arg != '-') return 0;
            val = strtol(arg, &endp, 10);
            while (*endp && isspace((unsigned char)*endp)) endp++;
            if (*endp != '\0') return 0;
            sra->cmd_tempo_arg = (int)val;
            return sra_exec_command(sra, SRA_CMD_SET_TEMPO);
        }
    }

    for (i = 0; i < sizeof(SRA_CMD_ALIASES) / sizeof(SRA_CMD_ALIASES[0]); i++) {
        if (sra_strieq(name, SRA_CMD_ALIASES[i].name))
            return sra_exec_command(sra, SRA_CMD_ALIASES[i].cmd);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* CheckCom: MIDI keyboard transport and arrangement commands           */
/* ------------------------------------------------------------------ */

void sra_check_com(SraCore *sra) {
    int cmd = (int)sra->msg - sra->offset;
    switch (cmd) {
    case CMD_SHIFT:
        sra->shift_f = 1;
        break;
    case CMD_FILLTO:
        sra_exec_command(sra, sra->shift_f ? SRA_CMD_MAIN_C
                                           : SRA_CMD_FILL_D);
        break;
    case CMD_FILLTV:
        sra_exec_command(sra, sra->shift_f ? SRA_CMD_MAIN_D
                                           : SRA_CMD_FILL_C);
        break;
    case CMD_START:
        sra_exec_command(sra, (!sra->shift_f || sra->start_f)
                                  ? SRA_CMD_START : SRA_CMD_SYNC_START);
        break;
    case CMD_IE:
        if (!sra->shift_f)      sra_exec_command(sra, SRA_CMD_INTRO_ENDING_B);
        else if (!sra->start_f) sra->func = 1;
        break;
    case CMD_FADEOUT:    sra_exec_command(sra, SRA_CMD_FADEOUT);        break;
    case CMD_INCTEMPO:   sra_exec_command(sra, SRA_CMD_TEMPO_UP);       break;
    case CMD_DECTEMPO:   sra_exec_command(sra, SRA_CMD_TEMPO_DOWN);     break;
    case CMD_CHMODE:     sra_exec_command(sra, SRA_CMD_CHORD_MODE);     break;
    case CMD_CHMBASSV:   sra_exec_command(sra, SRA_CMD_TOGGLE_MBASS);   break;
    case CMD_CHACCV:     sra_exec_command(sra, SRA_CMD_TOGGLE_ACC);     break;
    case CMD_CHACCBASSV: sra_exec_command(sra, SRA_CMD_TOGGLE_ACCBASS); break;
    case CMD_CHDRUMV:    sra_exec_command(sra, SRA_CMD_TOGGLE_DRUM);    break;
    }
}

/* ------------------------------------------------------------------ */
/* Fadeout helpers (used only inside sra_step)                          */
/* ------------------------------------------------------------------ */

/* `level` is the fade position, 0 (silent) to 127 (no attenuation) -
   NOT the Expression value to send.  Each channel gets its own
   sra->expr[] scaled by it, so a part playing at CC 11 = 80 fades
   80 -> 0 rather than jumping to `level` first and only then fading.
   Sending the raw level to every channel was why Fade Out used to get
   LOUDER before it got quieter: the fade starts near 127, which is
   above most parts' actual Expression. */
static void emit_volume_all(SraCore *sra, int level) {
    static const SRABYTE CH[] = {LOWER, MBASS, ACC1, ACC2, ACC3, ACC4,
                                 ACC5, ACC6, ACCBASS, DRUM, SUBDRUM};
    int i;
    sra_append(sra, 0xb0 | (SRABYTE)sra->key_ch);
    sra_append(sra, 0x0b);
    sra_append(sra, sra_fade_expr(sra, (SRABYTE)sra->key_ch, level));
    if (!sra->voice_lock) {
        sra_append(sra, 0xb0 | LOWER); sra_append(sra, 0x0b);
        sra_append(sra, sra_fade_expr(sra, LOWER, level));
    }
    /* CH[0] is LOWER, already handled above under the voice_lock guard. */
    for (i = 1; i < (int)(sizeof(CH) / sizeof(CH[0])); i++) {
        sra_append(sra, 0xb0 | CH[i]);
        sra_append(sra, 0x0b);
        sra_append(sra, sra_fade_expr(sra, CH[i], level));
    }
}

/* ------------------------------------------------------------------ */
/* sra_step: advance one time slice                                     */
/* ------------------------------------------------------------------ */

void sra_step(SraCore *sra) {
    if (sra->que_lock) return;

    if (!sra->start_f) sra_make_chord(sra);

    /* Update clock via platform timer callback */
    if (sra->cb.on_timer) sra->cb.on_timer(sra, sra->cb.userdata);

    sra->clock4 = (sra->now_usec + 1000000L - sra->clock) % 1000000L;
    if (sra->clock4 < 0) sra->clock4 = 0;
    sra->wait2 += sra->clock4;
    sra->clock  = sra->now_usec;

    if (sra->wait2 < sra->wait) return;
    sra->wait2 -= sra->wait;

    if (sra->clock3 == 0) sra_make_chord(sra);

    /* Fadeout */
    if (sra->fadeout_f == 127) { sra->clock2 = 0; sra->fadeout_f--; }
    if (sra->fadeout_f > 0) {
        sra->clock2 = (sra->clock2 + 1) % sra->fade_step;
        if (sra->clock2 == 0) {
            sra->fadeout_f--;
            emit_volume_all(sra, sra->fadeout_f);
        }
    } else if (sra->fadeout_f == -2) {
        emit_volume_all(sra, 127);
        sra->fadeout_f = -1;
    }

    if (!sra->start_f) goto check_sync;

    /* MIDI Clock: 24 pulses per quarter note (clock_div ticks apart).
       Chord detection shares the same resolution-scaled cadence
       (5 ticks at 120 PPQN / 480 bar ticks, 20 ticks at 480 PPQN / 1920). */
    {
        long cdiv = (sra->clock_div > 0) ? sra->clock_div : 5L;
        if (sra->clock5 == 0) sra_append(sra, 0xf8);
        sra->clock5 = (sra->clock5 + 1) % cdiv;
        sra->clock3 = (sra->clock3 + 1) % cdiv;
    }

    /* Method B: chord recognition (sra_make_chord) updates UI/chord state
       at clock3 == 0, while accompaniment re-voicing (key_change) waits
       for the next precomputed bar-subdivision grid line (chord_grids). */
    {
        long total_grids = (sra->chord_grids > 0) ? sra->chord_grids : 48L;
        long t           = (sra->t_time > 0) ? sra->t_time : 1L;
        int  cur_grid    = (int)((sra->a_time * total_grids) / t);

        if (cur_grid != sra->last_chord_grid) {
            sra->last_chord_grid = cur_grid;
            if (sra->key_change) {
                sra_count_note(sra);
                sra->key_change = 0;
            }
        }
    }
    if (!sra->start_f) return;

    /* Fill transition */
    if (sra->fill_f &&
        sra->session != 2 && sra->session != 4 &&
        sra->a_time <= (sra->t_time / (2 * sra->beat) * (2 * sra->beat - 1))) {
        sra->session      = 4 - (sra->var_f * 2);
        sra->session_time = 0;
        sra_all_note_off(sra);
        sra_count_note(sra);
        sra->fill_f = 0;
    }

    /* Bar boundary */
    if (sra->a_time == 0) {
        if (sra->pending_main_slot >= 0 && (sra->session == 1 || sra->session == 3)) {
            sra_all_note_off(sra);
            sra_apply_main_slot(sra, sra->pending_main_slot, sra->var_f);
            sra->pending_main_slot = -1;
            sra->ief2 = 1;
        }
        if (sra->ief2)              { sra_all_note_off(sra); sra->ief2 = 0; }
        if (sra->session == 1 && sra->var_f == 1) {
            sra_all_note_off(sra);
            sra->session = 3;
            sra->ml = sra->session_bars[sra->session_map[3]];
            if (sra->ml > 0 && sra->session_time >= sra->ml) sra->session_time = 0;
        } else if (sra->session == 3 && sra->var_f == 0) {
            sra_all_note_off(sra);
            sra->session = 1;
            sra->ml = sra->session_bars[sra->session_map[1]];
            if (sra->ml > 0 && sra->session_time >= sra->ml) sra->session_time = 0;
        }
        if (sra->ief && sra->session != 2 && sra->session != 4) {
            sra_all_note_off(sra);
            if (sra->ief == 2 && sra->il > 0) {
                sra->pending_ending_slot = -1;
                sra->session = 0;
            } else {
                if (sra->pending_ending_slot >= 0) {
                    sra->session_map[5] = (SRABYTE)sra->pending_ending_slot;
                    sra->el = sra->session_bars[sra->pending_ending_slot];
                    sra->pending_ending_slot = -1;
                }
                sra->session = 5;
            }
            sra->ief = 0;
            sra->pending_ie_level = -1;
            sra->session_time = 0;
            sra_lower_off(sra);
        }
    }

    /* Notify current beat (1..beat) on beat transitions and bar starts */
    {
        long t = (sra->t_time > 0) ? sra->t_time : 1L;
        int new_beat = 1 + (int)((sra->a_time * (long)sra->beat) / t);
        if (new_beat > (int)sra->beat) new_beat = (int)sra->beat;
        if (new_beat != sra->current_beat || sra->a_time == 0) {
            sra->current_beat = new_beat;
            sra_update_beat_str(sra);
            if (sra->cb.on_beat) sra->cb.on_beat(sra, sra->cb.userdata);
            if (!sra->start_f) return;
        }
    }

    sra_dump_sty(sra);
    sra->a_time++;

    if (sra->a_time == sra->t_time) {
        SRABYTE prev_session = sra->session;

        if (sra->session == 0 && sra->session_time == (sra->il - 1)) {
            sra->session = 2 * sra->var_f + 1;
            sra->session_time = 0;
            sra_lower_on(sra); sra->ief2 = 1;
        } else if (sra->session == 1 || sra->session == 3) {
            int cur_ml = (int)sra->session_bars[sra->session_map[sra->session]];
            if (cur_ml < 1) cur_ml = sra->ml;
            sra->session_time = (sra->session_time + 1) % cur_ml;
        } else if (sra->session == 2 || sra->session == 4) {
            sra->session = 2 * sra->var_f + 1;
            sra->session_time = 0;
        } else if (sra->session == 5 && !sra->ief &&
                   sra->pending_ending_slot < 0 &&
                   sra->session_time == (sra->el - 1)) {
            sra_exec_command(sra, SRA_CMD_START);
            return;
        } else {
            sra->session_time++;
        }

        /* A segment head must not inherit the previous segment's
           sustained notes.  ief2 clears them at the start of the new
           segment's first bar, before any of its own events play. */
        if (sra->session != prev_session) sra->ief2 = 1;

        sra->sty_index = -1;
        sra->active_chord_k = sra->chord_k;
        sra->a_time = sra->b_time = 0;
        sra->last_chord_grid = -1;
    }

check_sync:
    if (!sra->start_f && sra->sync_f && sra->chord_c) {
        sra_exec_command(sra, SRA_CMD_START);
    }
}

/* ------------------------------------------------------------------ */
/* ctrl.cfg MIDI-IN command mappings                                    */
/* ------------------------------------------------------------------ */

static char *sra_trim(char *s) {
    char *end;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return s;
    end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) end--;
    *end = '\0';
    return s;
}

static int sra_parse_int_range(const char *s, int lo, int hi, int *out) {
    char *endp = NULL;
    long v;
    if (!s || !isdigit((unsigned char)*s)) return 0;
    v = strtol(s, &endp, 10);
    if (*endp != '\0' || v < lo || v > hi) return 0;
    *out = (int)v;
    return 1;
}

/* Load MIDI-IN command mappings from `path` (e.g. "ctrl.cfg").
   Syntax per line:
     MIDIIN_SRA_CMD_<NAME>=Ch<1..16> <NoteOn|NoteOff|CC> <0..127> [0..127]
   (The optional 4th number applies to CC events: when present, the CC
   data2 value must match it exactly; when omitted, any CC value matches
   and is captured for commands such as SRA_CMD_SET_TEMPO.)
   Empty right-hand side or missing file simply leaves mappings unset.
   Returns 1 if file was opened and parsed, 0 if not found. */
int sra_load_ctrl_cfg(SraCore *sra, const char *path) {
    FILE *f;
    char  line[256];

    if (!sra || !path) return 0;
    memset(sra->midiin_cmds, 0, sizeof(sra->midiin_cmds));
    memset(sra->ctrl_cmds,   0, sizeof(sra->ctrl_cmds));

    f = fopen(path, "r");
    if (!f) return 0;

    while (fgets(line, sizeof(line), f)) {
        char *hash, *semi, *eq, *key, *val;
        char *tok_ch, *tok_ev, *tok_num, *tok_val = NULL, *p;
        struct SraMidiCmdRule *target_table = NULL;
        const char *cmd_name = NULL;
        int cmd_idx = -1;
        int ch = 0, num = 0, cc_val = -1, i;
        SRABYTE ev_type = SRA_MIDIIN_NONE;

        hash = strchr(line, '#');
        if (hash) *hash = '\0';
        semi = strchr(line, ';');
        if (semi) *semi = '\0';

        key = sra_trim(line);
        if (!*key) continue;

        eq = strchr(key, '=');
        if (!eq) continue;
        *eq = '\0';
        key = sra_trim(key);
        val = sra_trim(eq + 1);
        if (!*val) continue;

        if (sra_strinprefix(key, "MIDIIN_SRA_CMD_", 15)) {
            cmd_name = key + 15;
            target_table = sra->midiin_cmds;
        } else if (sra_strinprefix(key, "CTRL_SRA_CMD_", 13)) {
            cmd_name = key + 13;
            target_table = sra->ctrl_cmds;
        } else if (sra_strinprefix(key, "SRA_CMD_", 8)) {
            cmd_name = key + 8;
            target_table = sra->midiin_cmds;
        } else {
            continue;
        }

        for (i = 0; i < SRA_CMD_COUNT; i++) {
            if (sra_strieq(cmd_name, SRA_CMD_CANONICAL[i])) {
                cmd_idx = i;
                break;
            }
        }
        if (cmd_idx < 0) continue;

        /* Tokenise "<ChN> <NoteOn|NoteOff|CC> <0..127> [0..127]" */
        p = val;
        tok_ch = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (!*p) continue;
        *p++ = '\0';
        while (*p && isspace((unsigned char)*p)) p++;

        tok_ev = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (!*p) continue;
        *p++ = '\0';
        while (*p && isspace((unsigned char)*p)) p++;

        tok_num = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (*p) {
            *p++ = '\0';
            while (*p && isspace((unsigned char)*p)) p++;
            if (*p) {
                tok_val = p;
                while (*p && !isspace((unsigned char)*p)) p++;
                if (*p) *p = '\0';
            }
        }

        if (!sra_strinprefix(tok_ch, "Ch", 2) ||
            !sra_parse_int_range(tok_ch + 2, 1, 16, &ch))
            continue;

        if (sra_strieq(tok_ev, "NoteOn"))       ev_type = SRA_MIDIIN_NOTEON;
        else if (sra_strieq(tok_ev, "NoteOff")) ev_type = SRA_MIDIIN_NOTEOFF;
        else if (sra_strieq(tok_ev, "CC"))      ev_type = SRA_MIDIIN_CC;
        else continue;

        if (!sra_parse_int_range(tok_num, 0, 127, &num)) continue;

        if (tok_val) {
            if (ev_type != SRA_MIDIIN_CC) continue;
            if (!sra_parse_int_range(tok_val, 0, 127, &cc_val)) continue;
        }

        target_table[cmd_idx].type     = ev_type;
        target_table[cmd_idx].channel  = (SRABYTE)(ch - 1);
        target_table[cmd_idx].number   = (SRABYTE)num;
        target_table[cmd_idx].cc_value = cc_val;
    }

    fclose(f);
    return 1;
}

static int sra_match_midi_cmd_table(SraCore *sra,
                                    const struct SraMidiCmdRule *table,
                                    SRABYTE raw_status,
                                    SRABYTE data1, SRABYTE data2) {
    SRABYTE status_type = raw_status & (SRABYTE)0xf0;
    SRABYTE ch          = raw_status & (SRABYTE)0x0f;
    SRABYTE ev_type;
    int     i;

    if (!sra || !table) return 0;

    if (status_type == 0x90) {
        ev_type = (data2 > 0) ? SRA_MIDIIN_NOTEON : SRA_MIDIIN_NOTEOFF;
    } else if (status_type == 0x80) {
        ev_type = SRA_MIDIIN_NOTEOFF;
    } else if (status_type == 0xB0) {
        ev_type = SRA_MIDIIN_CC;
    } else {
        return 0;
    }

    for (i = 0; i < SRA_CMD_COUNT; i++) {
        if (table[i].type    != ev_type) continue;
        if (table[i].channel != ch)      continue;
        if (table[i].number  != data1)   continue;

        if (ev_type == SRA_MIDIIN_CC) {
            if (table[i].cc_value >= 0 &&
                data2 != (SRABYTE)table[i].cc_value)
                continue;
            sra->last_midiin_cc_val = data2;
            sra->midiin_cc_val[i]   = data2;
            if (i == SRA_CMD_SET_TEMPO)
                sra->cmd_tempo_arg = (int)data2 * 2;
        }
        sra_exec_command(sra, (SraCommand)i);
        return 1;
    }
    return 0;
}

int sra_check_midiin_cmd(SraCore *sra, SRABYTE raw_status,
                         SRABYTE data1, SRABYTE data2) {
    return sra_match_midi_cmd_table(sra, sra->midiin_cmds,
                                    raw_status, data1, data2);
}

int sra_check_ctrl_cmd(SraCore *sra, SRABYTE raw_status,
                       SRABYTE data1, SRABYTE data2) {
    return sra_match_midi_cmd_table(sra, sra->ctrl_cmds,
                                    raw_status, data1, data2);
}
