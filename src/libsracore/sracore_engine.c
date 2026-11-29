/* sracore_engine.c — real-time step, style playback, transport commands */

#include "sracore_private.h"

/* ------------------------------------------------------------------ */
/* CountNote: re-apply voices for the current session position          */
/* ------------------------------------------------------------------ */

void sra_count_note(SraCore *sra) {
    int     i, j;
    int     note_msg;
    SRABYTE c, d, e;
    SRABYTE *buf  = sra->style_buf;
    int      kind = (int)sra->chord_k;
    int      sess = (int)sra->session;
    int      stime= (int)sra->session_time;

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
                e  = (SRABYTE)(e * sra->acc_vf * sra->chord_c);
                d += sra->chord_v[d % 12];
                d += sra->chordd;
                if (sra->chordd >= 8) d -= 12;
            }
            sra_inc_voice(sra, c, d, e);
        }
    }

    /* Replay style events up to the current tick position */
    sra->b_time  = 0;
    sra->sty_index = -1;

    while (sra->b_time < sra->a_time) {
        long base = sra->sty_ptr[kind][sess][stime];
        c = buf[base + (++sra->sty_index)];
        if (c >= 0x80) {
            if (c == (SRABYTE)0xff) {
                sra->msg = (SRABYTE)(CMD_START + sra->offset);
                sra_check_com(sra);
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
                    e  = (SRABYTE)(e * sra->acc_vf * sra->chord_c);
                    d += sra->chord_v[d % 12];
                    d += sra->chordd;
                    if (sra->chordd >= 8) d -= 12;
                } else if (ch == ACCBASS) {
                    e = (SRABYTE)(e * sra->acc_bass_vf * sra->chord_c);
                    if (sra->chordd == sra->bass) {
                        if (d % 12 != 0) d += sra->chord_v[d % 12];
                        d += sra->chordd;
                        if (sra->chordd >= 4) d -= 12;
                    } else {
                        d = sra->bass + 24;
                    }
                    if (d < 28) d += 12;
                } else {
                    e = 0;
                }
                if (e) sra_inc_voice(sra, c, d, e);
                else   sra_dec_voice(sra, c, d);
            } else if ((c & 0xb0) == 0xb0) {
                if (d == 0)  sra->prog_t[c & 0x0f][0] = e;
                else if (d == 32) sra->prog_t[c & 0x0f][1] = e;
                else if (d == MIDI_CC_SRA_GCV)
                    sra->gcv[c & 0x0f] = (SRABYTE)(e >= 64);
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
        if (sra->voice[i][0] != 0x00) {
            sra_append(sra, sra->voice[i][0]);
            sra_append(sra, sra->voice[i][1]);
            sra_append(sra, sra->voice[i][2]);
            j++;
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
    int      kind = (int)sra->chord_k;
    int      sess = (int)sra->session;
    int      stime= (int)sra->session_time;
    int      i;

    while (sra->a_time == sra->b_time) {
        long base = sra->sty_ptr[kind][sess][stime];
        c = buf[base + (++sra->sty_index)];
        if (c >= 0x80) {
            if (c == (SRABYTE)0xff) {
                sra->msg = (SRABYTE)(CMD_START + sra->offset);
                sra_check_com(sra);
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
                    e  = (SRABYTE)(e * sra->acc_vf * sra->chord_c);
                    d += sra->chord_v[d % 12];
                    d += sra->chordd;
                    if (sra->chordd >= 8) d -= 12;
                } else if (ch == ACCBASS) {
                    e = (SRABYTE)(e * sra->acc_bass_vf * sra->chord_c);
                    if (sra->chordd == sra->bass) {
                        if (d % 12 != 0) d += sra->chord_v[d % 12];
                        d += sra->chordd;
                        if (sra->chordd >= 4) d -= 12;
                    } else {
                        d = sra->bass + 24;
                    }
                    if (d < 28) d += 12;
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
                    sra->gcv[c & 0x0f] = (SRABYTE)(e >= 64);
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
/* CheckCom: transport and arrangement commands                          */
/* ------------------------------------------------------------------ */

void sra_check_com(SraCore *sra) {
    int cmd = (int)sra->msg - sra->offset;
    switch (cmd) {
    case CMD_SHIFT:
        sra->shift_f = 1;
        break;
    case CMD_FILLTO:
        if (!sra->shift_f && sra->start_f) sra->fill_f = 1;
        sra->var_f = 0;
        break;
    case CMD_FILLTV:
        if (!sra->shift_f && sra->start_f) sra->fill_f = 1;
        sra->var_f = 1;
        break;
    case CMD_START:
        if (!sra->shift_f || sra->start_f) {
            if (sra->start_f) {
                sra_chord_off(sra);
                sra->key_on_count = 0;
                sra_lower_on(sra);
                sra_all_note_off(sra);
                if (sra->clock_f) sra_append(sra, 0xfc);
            } else {
                sra_reset(sra, 1);
                sra->sty_index = -1;
                sra->a_time = sra->b_time = 0;
                sra->session_time = 0;
                sra->clock3 = 0;
                if (!sra->ief) sra->session = 1 + (2 * sra->var_f);
                else           { sra->session = 0; sra_lower_off(sra); }
                if (sra->clock_f) sra_append(sra, 0xfa);
            }
            sra->start_f = 1 - sra->start_f;
            sra->sync_f = sra->ief = sra->fill_f = 0;
        } else {
            sra->sync_f = 1;
            sra_chord_off(sra);
        }
        break;
    case CMD_IE:
        if (!sra->shift_f) sra->ief = 1;
        else if (!sra->start_f) sra->func = 1;
        break;
    case CMD_FADEOUT:
        if (sra->fadeout_f == -1) sra->fadeout_f = 127;
        else                      sra->fadeout_f = -2;
        break;
    case CMD_INCTEMPO:
        if (sra->tempo < 250) { sra->tempo++; sra_set_clock(sra); }
        break;
    case CMD_DECTEMPO:
        if (sra->tempo > 20)  { sra->tempo--; sra_set_clock(sra); }
        break;
    case CMD_CHMODE:
        if (sra->mode) { sra_chord_off(sra); sra->key_on_count = 0; }
        sra->mode = 1 - sra->mode;
        break;
    case CMD_CHMBASSV:   sra->mbass_vf    = 1 - sra->mbass_vf;    break;
    case CMD_CHACCV:     sra->acc_vf      = 1 - sra->acc_vf;      break;
    case CMD_CHACCBASSV: sra->acc_bass_vf = 1 - sra->acc_bass_vf; break;
    case CMD_CHDRUMV:    sra->drum_vf     = 1 - sra->drum_vf;     break;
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
       It gets its own counter so that chord detection above keeps the
       original every-5-ticks cadence unchanged. */
    if (sra->clock5 == 0) sra_append(sra, 0xf8);
    sra->clock5 = (sra->clock5 + 1) % sra->clock_div;
    sra->clock3 = (sra->clock3 + 1) % 5;

    if (sra->key_change) {
        sra_all_note_off(sra);
        sra_count_note(sra);
        sra->key_change = 0;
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
        if (sra->ief2)              { sra_all_note_off(sra); sra->ief2 = 0; }
        if (sra->session == 1 && sra->var_f == 1) { sra_all_note_off(sra); sra->session = 3; }
        else if (sra->session == 3 && sra->var_f == 0) { sra_all_note_off(sra); sra->session = 1; }
        if (sra->ief && sra->session != 2 && sra->session != 4) {
            sra_all_note_off(sra);
            sra->ief = 0; sra->session = 5; sra->session_time = 0;
            sra_lower_off(sra);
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
            sra->session_time = (sra->session_time + 1) % sra->ml;
        } else if (sra->session == 2 || sra->session == 4) {
            sra->session = 2 * sra->var_f + 1;
            sra->session_time = 0;
        } else if (sra->session == 5 && sra->session_time == (sra->el - 1)) {
            sra->msg = (SRABYTE)(CMD_START + sra->offset);
            sra_check_com(sra);
            return;
        } else {
            sra->session_time++;
        }

        /* A segment head must not inherit the previous segment's
           sustained notes.  ief2 clears them at the start of the new
           segment's first bar, before any of its own events play. */
        if (sra->session != prev_session) sra->ief2 = 1;

        sra->sty_index = -1;
        sra->a_time = sra->b_time = 0;
    }

check_sync:
    if (!sra->start_f && sra->sync_f && sra->chord_c) {
        sra->msg = (SRABYTE)(CMD_START + sra->offset);
        sra_check_com(sra);
    }
}
