/* sracore.c — lifecycle, queue, MIDI I/O, public API wrappers */

#include "sracore_private.h"

/* ------------------------------------------------------------------ */
/* Lifecycle                                                            */
/* ------------------------------------------------------------------ */

SraCore *sracore_create(void) {
    SraCore *sra = (SraCore *)calloc(1, sizeof(SraCore));
    if (!sra) return NULL;
    /* match original default initialisers */
    sra->key_off_count   = -1;
    sra->bass_lock       = -1;
    sra->fadeout_f          = -1;
    sra->last_chord_grid    = -1;
    sra->pending_main_slot  = -1;
    sra->pending_ending_slot = -1;
    sra->pending_ie_level    = -1;
    sra->mbass_vf      = 1;
    sra->acc_vf        = 1;
    sra->acc_bass_vf     = 1;
    sra->drum_vf         = 1;
    sra->fill_switch     = 1;
    sra->on_bass         = 1;
    sra->split_point     = CMD_UPPERD;
    strcpy(sra->style_name, "style");
#if SRA_DEDUP_PC_PB_CC
    {
        int i;
        memset(sra->out_last_pc, -1, sizeof(sra->out_last_pc));
        for (i = 0; i < 16; i++) sra->out_last_pb[i] = -1;
        memset(sra->out_last_cc, -1, sizeof(sra->out_last_cc));
    }
#endif
    return sra;
}

void sracore_destroy(SraCore *sra) {
    if (!sra) return;
    free(sra->style_buf);
    free(sra->backup);
    free(sra);
}

void sracore_set_channel(SraCore *sra, int channel, int offset) {
    sra->key_ch = channel;
    sra->offset = offset;
}

void sracore_set_split_point(SraCore *sra, int note) {
    if (!sra) return;
    if (note < 1) note = 1;
    if (note > 127) note = 127;
    if (sra->split_point != note) {
        sra->split_point = note;
        sra->key_on_count = 0;
        if (sra->style_buf) sra_chord_off(sra);
    }
}

int sracore_get_split_point(const SraCore *sra) {
    return sra ? sra->split_point : CMD_UPPERD;
}

void sracore_set_callbacks(SraCore *sra, const SraCallbacks *cb) {
    sra->cb = *cb;
}

int sracore_init(SraCore *sra) {
    sra->style_buf = (SRABYTE *)malloc(STYLESIZE);
    if (!sra->style_buf) {
        sra_do_error(sra, 1);
        return 1;
    }

    /* Rollback snapshot: optional.  Without it a failed style switch
       cannot restore the previous style, but the engine still runs. */
#if SRA_STYLE_LOAD_BACKUP
    sra->backup       = (SraStyleBackup *)calloc(1, sizeof(SraStyleBackup));
#else
    sra->backup       = NULL;
#endif
    sra->backup_valid = 0;

    sra_load_ctrl_cfg(sra, "ctrl.cfg");

    sra->tempo        = 120;
    sra->beat         = 4;
    sra->note_value   = 4;
    sra->t_time       = 480;
    sra->style_loaded = 0;
    sra_set_clock(sra);

    sra->chordd  = 0;
    sra->bass    = 0;
    sra->chord_k = 0;
    sra->active_chord_k = 0;
    /* chord_v set to major voicing (all zeros) by sra_set_chord, but
       we need a valid pointer before any chord is detected */
    {
        static const signed char zero_voicing[12] = {0};
        sra->chord_v = zero_voicing;
    }
    sra_reset(sra, 0);
    /* seed the clock — on_timer must set now_usec before returning */
    if (sra->cb.on_timer) sra->cb.on_timer(sra, sra->cb.userdata);
    sra->clock = sra->now_usec;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Error / shutdown helpers                                             */
/* ------------------------------------------------------------------ */

/* Record the code and tell the host about it, then return.  The engine
   does not terminate the process: every caller is responsible for
   leaving the engine in a usable state (sra_load_style() rolls the
   previous style back, sracore_init() propagates the code outwards). */
void sra_do_error(SraCore *sra, int code) {
    sra->last_error = code;
    if (sra->cb.on_error)
        sra->cb.on_error(sra, code, sra->cb.userdata);
}

/* Function mode + Shift: the player asked to shut down.  This is a
   normal exit request, not an error, so it has its own channel. */
void sra_request_quit(SraCore *sra) {
    if (!sra) return;
    if (sra->start_f) {
        sra_exec_command(sra, SRA_CMD_STOP);
    } else {
        sra_chord_off(sra);
        sra_all_note_off(sra);
    }
    sra->quit_f = 1;
    if (sra->cb.on_quit)
        sra->cb.on_quit(sra, sra->cb.userdata);
}

int sracore_last_error(const SraCore *sra) {
    return sra->last_error;
}

void sracore_clear_error(SraCore *sra) {
    sra->last_error = 0;
}

int sracore_should_quit(const SraCore *sra) {
    return sra->quit_f;
}

/* ------------------------------------------------------------------ */
/* Output queue                                                         */
/* ------------------------------------------------------------------ */

void sra_append(SraCore *sra, SRABYTE b) {
    sra->queue[sra->que_t] = b;
    sra->que_t = (sra->que_t + 1) % MAXQUEUE;
}

/* ------------------------------------------------------------------ */
/* MIDI input                                                           */
/* ------------------------------------------------------------------ */

/* Decode one incoming keyboard MIDI message, route it through the
   arranger.  raw_status channel bits are replaced with key_ch. */
int sracore_midi_ctrl_in(SraCore *sra,
                         SRABYTE raw_status, SRABYTE data1, SRABYTE data2) {
    return sra_check_ctrl_cmd(sra, raw_status, data1, data2);
}

void sracore_midi_in(SraCore *sra,
                     SRABYTE raw_status, SRABYTE data1, SRABYTE data2) {
    SRABYTE msg2;
    SRABYTE msg;
    SRABYTE msg3 = 0xFF; /* 0xFF = "no key event this message" */

    /* Check ctrl.cfg MIDI-IN command mappings first using the raw
       status byte (preserving the original MIDI channel).  Matched
       messages execute the command and emit no sound. */
    if (sra_check_midiin_cmd(sra, raw_status, data1, data2))
        return;

    msg2 = raw_status & (SRABYTE)0xf0;
    msg  = msg2 | (SRABYTE)sra->key_ch;

    switch (msg2) {
    case 0x80:
        /* Note-off: convert to note-on vel=0 on key_ch */
        msg3 = 0x00;
        msg  = 0x90 | (SRABYTE)sra->key_ch;
        sra_append(sra, msg);
        sra_append(sra, data1 + sra->offset3 + sra->offset4);
        sra_append(sra, msg3);
        break;
    case 0x90:
        msg3 = data2;
        sra_append(sra, msg);
        sra_append(sra, data1 + sra->offset3 + sra->offset4);
        sra_append(sra, msg3);
        break;
    case 0xb0:
    case 0xe0:
        sra_append(sra, msg);
        sra_append(sra, data1);
        sra_append(sra, data2);
        break;
    case 0xc0:
        sra_append(sra, msg);
        sra_append(sra, data1);
        break;
    default:
        break;
    }

    /* After 0x80 conversion, msg became 0x90|key_ch, so both
       note-on and note-off enter the chord detection path. */
    sra->msg = msg;
    if (msg == (SRABYTE)(0x90 | sra->key_ch) && msg3 != 0xFF) {
        /* key_v is the velocity the chord functions will store */
        sra->key_v = msg3;
        if (msg3) sra_check_key_on(sra);
        else      sra_check_key_off(sra);
    }
}

/* ------------------------------------------------------------------ */
/* MIDI output                                                          */
/* ------------------------------------------------------------------ */

/* Returns number of bytes written (0 = empty, 1–3 = one message). */
int sracore_drain_output(SraCore *sra, SRABYTE buf[3]) {
    SRABYTE status, msg2, d1, d2;
    int     n;

    while (sra->que_h != sra->que_t) {
        status = sra->queue[sra->que_h];
        msg2   = status & (SRABYTE)0xf0;
        sra->que_h = (sra->que_h + 1) % MAXQUEUE;
        d1 = sra->queue[sra->que_h % MAXQUEUE];
        d2 = sra->queue[(sra->que_h + 1) % MAXQUEUE];

        switch (msg2) {
        /* 0x80 (Note Off) is listed for completeness.  Nothing queues one
           today - sracore_midi_in() rewrites an incoming Note Off as Note
           On velocity 0, and the style path normalises the same way (see
           sra_dump_sty()) - but it used to: before that normalisation a
           format B style's real Note Offs reached the queue, fell through
           to `default:` here and were drained as ONE byte, leaving their
           two data bytes behind to be read as the next message's status.
           A missing case in this table silently corrupts the whole output
           stream, so it covers every three-byte channel message whether or
           not anything currently produces it. */
        case 0x80: case 0x90: case 0xa0: case 0xb0: case 0xe0:
            buf[0] = status; buf[1] = d1; buf[2] = d2;
            sra->que_h = (sra->que_h + 2) % MAXQUEUE;
            n = 3;
            break;
        case 0xc0: case 0xd0:
            buf[0] = status; buf[1] = d1;
            sra->que_h = (sra->que_h + 1) % MAXQUEUE;
            n = 2;
            break;
        default: /* 0xf0 and single-byte system messages */
            buf[0] = status;
            n = 1;
            break;
        }

        /* Unconditionally drop internal SRA CCs (GCV/NTR/HighKey) before
           they reach any external MIDI OUT device. */
        if (msg2 == 0xb0) {
            SRABYTE cc_num = (SRABYTE)(d1 & 0x7f);
            if (cc_num == (SRABYTE)MIDI_CC_SRA_GCV ||
                cc_num == (SRABYTE)MIDI_CC_SRA_NTR ||
                cc_num == (SRABYTE)MIDI_CC_SRA_HIGHKEY)
                continue;
        }

#if SRA_DEDUP_PC_PB_CC
        if (msg2 == 0xc0) {
            int         ch  = status & 0x0f;
            signed char val = (signed char)(d1 & 0x7f);
            if (sra->out_last_pc[ch] == val)
                continue;
            sra->out_last_pc[ch] = val;
        } else if (msg2 == 0xe0) {
            int ch  = status & 0x0f;
            int val = ((int)(d2 & 0x7f) << 7) | (int)(d1 & 0x7f);
            if (sra->out_last_pb[ch] == val)
                continue;
            sra->out_last_pb[ch] = val;
        } else if (msg2 == 0xb0) {
            int         ch  = status & 0x0f;
            int         cc  = d1 & 0x7f;
            signed char val = (signed char)(d2 & 0x7f);
            if (cc != 120 && cc != 123) {
                if (sra->out_last_cc[ch][cc] == val)
                    continue;
                sra->out_last_cc[ch][cc] = val;
            }
        }
#endif

#if SRA_DEDUP_NOTEOFF
        if (msg2 == 0x90 && (d2 & 0x7f) > 0) {
            sra->out_note_on[status & 0x0f][d1 & 0x7f] = 1;
        } else if (msg2 == 0x80 || (msg2 == 0x90 && (d2 & 0x7f) == 0)) {
            int ch   = status & 0x0f;
            int note = d1 & 0x7f;
            if (!sra->out_note_on[ch][note])
                continue;
            sra->out_note_on[ch][note] = 0;
        } else if (msg2 == 0xb0 && ((d1 & 0x7f) == 120 || (d1 & 0x7f) == 123)) {
            memset(sra->out_note_on[status & 0x0f], 0, 128);
        }
#endif
        return n;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Clock                                                                */
/* ------------------------------------------------------------------ */

void sracore_set_now_usec(SraCore *sra, long usec) { sra->now_usec = usec; }
long sracore_get_now_usec(const SraCore *sra)       { return sra->now_usec; }

int sracore_is_ahead(const SraCore *sra) {
    return sra->wait2 < sra->wait;
}

/* ------------------------------------------------------------------ */
/* Public step (delegates to internal)                                  */
/* ------------------------------------------------------------------ */

void sracore_step(SraCore *sra) { sra_step(sra); }

/* ------------------------------------------------------------------ */
/* Display queries                                                      */
/* ------------------------------------------------------------------ */

const char *sracore_chord_name(const SraCore *sra)   { return sra->chord_name; }
SRABYTE     sracore_tempo(const SraCore *sra)        { return sra->tempo; }
SRABYTE     sracore_beats_per_bar(const SraCore *sra){ return sra->beat; }
SRABYTE     sracore_note_value(const SraCore *sra)   { return sra->note_value; }
int         sracore_current_beat(const SraCore *sra) { return sra->current_beat; }

void sra_update_beat_str(SraCore *sra) {
    int n, i;
    if (!sra || sra->current_beat <= 0 || sra->beat <= 0) {
        if (sra) sra->beat_str[0] = '\0';
        return;
    }
    n = (int)sra->beat;
    if (n > MAXSESSION) n = MAXSESSION;
    for (i = 0; i < n; i++)
        sra->beat_str[i] = '.';
    if (sra->current_beat <= n)
        sra->beat_str[sra->current_beat - 1] = '@';
    sra->beat_str[n] = '\0';
}

const char *sracore_beat_str(const SraCore *sra) {
    return sra ? sra->beat_str : "";
}

int sracore_get_status(const SraCore *sra, SraStatus *out) {
    if (!sra || !out) return 0;
    memset(out, 0, sizeof(*out));

    out->style_loaded = sra->style_loaded;
    memcpy(out->style_name, sra->style_name, sizeof(out->style_name));
    out->style_name[sizeof(out->style_name) - 1] = '\0';
    out->tempo         = (int)sra->tempo;
    out->beats_per_bar = (int)sra->beat;
    out->note_value    = (int)sra->note_value;
    memcpy(out->section_bars, sra->session_bars, sizeof(out->section_bars));

    out->playing           = (int)sra->start_f;
    out->sync_start        = (int)sra->sync_f;
    out->fadeout           = (sra->fadeout_f >= 0) ? 1 : 0;
    out->fill_pending      = (int)sra->fill_f;
    out->ie_pending        = (int)sra->ief;
    out->pending_main_slot = sra->pending_main_slot;
    if (sra->start_f && sra->session < 6) {
        int slot = (int)sra->session_map[sra->session];
        int tb   = (int)sra->session_bars[slot];
        if (tb == 0) {
            tb = (sra->session == 0) ? (int)sra->il :
                 (sra->session == 5) ? (int)sra->el : (int)sra->ml;
        }
        out->active_slot = slot;
        out->current_bar = (int)sra->session_time + 1;
        out->total_bars  = tb;
    } else {
        out->active_slot = -1;
        out->current_bar = 0;
        out->total_bars  = 0;
    }
    out->current_beat = sra->current_beat;
    memcpy(out->beat_str, sra->beat_str, sizeof(sra->beat_str));
    out->beat_str[sizeof(out->beat_str) - 1] = '\0';

    memcpy(out->chord_name, sra->chord_name, sizeof(out->chord_name));
    out->chord_name[sizeof(out->chord_name) - 1] = '\0';
    out->chord_active = (int)sra->chord_c;

    out->part_mbass    = (int)sra->mbass_vf;
    out->part_acc      = (int)sra->acc_vf;
    out->part_acc_bass = (int)sra->acc_bass_vf;
    out->part_drum     = (int)sra->drum_vf;
    out->midi_clock    = (int)sra->clock_f;
    out->fill_switch   = (int)sra->fill_switch;
    out->chord_mode    = (int)sra->mode;
    out->on_bass       = (int)sra->on_bass;
    out->func_mode     = (int)sra->func;

    out->key_channel         = sra->key_ch;
    out->transpose           = sra->offset4;
    out->octave_offset       = sra->offset3;
    out->lower_octave_offset = sra->offset2;
    out->melody_patch        = (int)sra->patch;

    out->last_error  = sra->last_error;
    out->should_quit = sra->quit_f;
    return 1;
}

/* ------------------------------------------------------------------ */
/* External command / style control                                     */
/* ------------------------------------------------------------------ */

int sracore_command(SraCore *sra, SraCommand cmd) {
    return sra_exec_command(sra, cmd);
}

int sracore_set_tempo(SraCore *sra, int bpm) {
    if (!sra) return 0;
    sra->cmd_tempo_arg = bpm;
    return sra_exec_command(sra, SRA_CMD_SET_TEMPO);
}

int sracore_command_by_name(SraCore *sra, const char *name) {
    return sra_exec_command_by_name(sra, name);
}

const char *sracore_command_name(SraCommand cmd) {
    return sra_command_name(cmd);
}

int sracore_load_style(SraCore *sra, int style_num) {
    if (!sra || style_num < 0 || style_num > 127) return 0;
    return sra_load_style(sra, style_num);
}

int sracore_load_style_memory(SraCore *sra, const void *data, size_t len,
                              SraStyleSource src_type) {
    return sra_load_style_memory(sra, data, len, src_type);
}
