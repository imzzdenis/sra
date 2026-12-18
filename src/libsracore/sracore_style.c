/* sracore_style.c — style file loading, voice management, session, program */

#include "sracore_private.h"
#include "smf.h"
#include "stl.h"
#include "sty.h"

/* ------------------------------------------------------------------ */
/* Timing                                                               */
/* ------------------------------------------------------------------ */

void sra_set_clock(SraCore *sra) {
    /* Microseconds per tick.  The original expression was
       500000/tempo, which silently assumed 120 ticks per beat - the
       resolution every format A style file happens to use.  Format B
       styles converted from .STY carry SMF division 1920, so the
       ticks-per-beat has to come from the style itself:

           wait = 60,000,000 / (BPM * ticks_per_beat)

       For ticks_per_beat == 120 this is arithmetically identical to the
       old expression, so format A timing is bit-for-bit unchanged. */
    long bpm = sra->tempo ? (long)sra->tempo : 120L;
    long nv  = sra->note_value ? (long)sra->note_value : 4L;
    /* `tempo` is QUARTER-NOTE BPM (that is what an SMF Set Tempo encodes
       and what the SRA metadata carries), so the divisor must be ticks
       per QUARTER NOTE, not ticks per beat.  For x/4 the two are the
       same; for 6/8 a beat is an eighth note, so ticks-per-beat is half
       a quarter's worth and using it would play the style at half
       speed.  ticks_per_quarter = t_time * note_value / (beat * 4). */
    long tpq = (sra->beat && sra->t_time)
                 ? sra->t_time * nv / ((long)sra->beat * 4L) : 120L;
    if (tpq < 1) tpq = 1;
    sra->wait = 60000000L / (bpm * tpq);
    if (sra->wait < 1) sra->wait = 1;

    /* Fade Out step length, so the whole fade lasts FADEOUT_USEC no
       matter what the tempo or the tick resolution is. */
    sra->fade_step = FADEOUT_USEC / ((long)FADEOUT_STEPS * sra->wait);
    if (sra->fade_step < 1) sra->fade_step = 1;

    /* MIDI Clock: 24 pulses per quarter note, whatever the style's own
       tick resolution is.  At tpq == 120 this is 5, the value the pulse
       used to be hard-coded to. */
    sra->clock_div = tpq / MIDI_CLOCK_PPQN;
    if (sra->clock_div < 1) sra->clock_div = 1;

    /* Precompute total chord-quantize grids per bar once on style load. */
    {
        int div = (SRA_CHORD_GRID_DIVISOR > 0) ? SRA_CHORD_GRID_DIVISOR : 1;
        int base, t, grids_per_beat;
        switch (sra->note_value) {
        case 2:  base = 24; break;
        case 4:  base = 12; break;
        case 8:  base = 6;  break;
        case 16: base = 2;  break;
        default: base = 12; break;
        }
        t = base / div;
        if (t < 2)      grids_per_beat = 1;
        else if (t < 4) grids_per_beat = 2;
        else            grids_per_beat = t;

        sra->chord_grids = (sra->beat > 0)
            ? ((long)sra->beat * (long)grids_per_beat) : 48L;
    }

    if (sra->wait2 >= sra->wait) sra->wait2 = sra->wait - 1;
    if (sra->cb.on_tempo) sra->cb.on_tempo(sra, sra->cb.userdata);
}

/* ------------------------------------------------------------------ */
/* Voice management                                                     */
/* ------------------------------------------------------------------ */

/* A channel can only be sounding one instance of a given note number at
   a time, so re-striking a note that is already open REPLACES it rather
   than adding a second entry.  Without that, the table accumulates
   duplicates that sra_dec_voice() can never fully clear: it removes one
   entry per note off, so every unmatched re-strike leaks a voice that
   sra_count_note() then re-sounds on every later chord change - heard
   as a stray note, usually a long one, that does not belong to the
   section being played.

   Two things make a re-strike common.  At load time a style may strike
   a note that is still open from earlier, and the duplicate is copied
   into that bar's sty_session_note snapshot.  At playback time
   sra_count_note() first re-applies the previous bar's snapshot and
   then replays the current bar from its start, so any note the style
   re-strikes within the bar arrives twice.  SRA format A rarely showed
   either, because only ACC3/ACC4 are sustained there and a pad part
   seldom re-strikes the same note; format B's GCV marks far more parts
   as sustained, including phrase-like ones that do. */
void sra_inc_voice(SraCore *sra, SRABYTE cmd, SRABYTE note, SRABYTE vel) {
    int i, free_slot = -1;
    for (i = 0; i < MAXVOICE; i++) {
        if (sra->voice[i][0] == cmd && sra->voice[i][1] == note) {
            sra->voice[i][2] = vel;     /* already sounding: re-strike it */
            return;
        }
        if (free_slot < 0 && sra->voice[i][0] == 0x00) free_slot = i;
    }
    if (free_slot < 0) return;          /* table full - note dropped */
    sra->voice[free_slot][0] = cmd;
    sra->voice[free_slot][1] = note;
    sra->voice[free_slot][2] = vel;
    sra->voice_count++;
}

void sra_dec_voice(SraCore *sra, SRABYTE cmd, SRABYTE note) {
    int i;
    for (i = 0; i < MAXVOICE; i++) {
        if (sra->voice[i][0] == cmd && sra->voice[i][1] == note) {
            sra->voice[i][0] = 0x00;
            sra->voice_count--;
            return;
        }
    }
}

void sra_all_note_off(SraCore *sra) {
    int i;
    for (i = 0; sra->voice_count; i++) {
        if (sra->voice[i][0] != 0x00) {
            sra_append(sra, sra->voice[i][0]);
            sra_append(sra, sra->voice[i][1]);
            sra_append(sra, 0x00);
            sra->voice[i][0] = 0x00;
            sra->voice_count--;
        }
    }
    sra->bass_lock = -1;
}

SRABYTE sra_fade_expr(const SraCore *sra, SRABYTE channel, int level) {
    unsigned base = sra->expr[channel & 0x0f];
    if (level <= 0)   return 0;
    if (level >= 127) return (SRABYTE)base;
    return (SRABYTE)((base * (unsigned)level) / 127u);
}

void sra_lower_on(SraCore *sra) {
    int level = (sra->fadeout_f >= 0) ? sra->fadeout_f : 127;
    sra_append(sra, 0xb0 | LOWER);
    sra_append(sra, 0x0b);
    sra_append(sra, sra_fade_expr(sra, LOWER, level));
    sra->voice_lock = 0;
}

void sra_lower_off(SraCore *sra) {
    sra_append(sra, 0xb0 | LOWER);
    sra_append(sra, 0x0b);
    sra_append(sra, 0x00);
    sra->voice_lock = 1;
}

/* ------------------------------------------------------------------ */
/* Program change handling                                              */
/* ------------------------------------------------------------------ */

void sra_prog_change(SraCore *sra, SRABYTE ch) {
    if (sra->prog_t[ch][0] == sra->prog[ch][0] &&
        sra->prog_t[ch][1] == sra->prog[ch][1]) {
        if (sra->prog_t[ch][2] != sra->prog[ch][2]) {
            sra_append(sra, (SRABYTE)(ch | 0xc0));
            sra_append(sra, sra->prog[ch][2] = sra->prog_t[ch][2]);
        }
    } else {
        sra_append(sra, (SRABYTE)(ch | 0xb0)); sra_append(sra, 0);
        sra_append(sra, sra->prog[ch][0] = sra->prog_t[ch][0]);
        sra_append(sra, (SRABYTE)(ch | 0xb0)); sra_append(sra, 32);
        sra_append(sra, sra->prog[ch][1] = sra->prog_t[ch][1]);
        sra_append(sra, (SRABYTE)(ch | 0xc0));
        sra_append(sra, sra->prog[ch][2] = sra->prog_t[ch][2]);
    }
}

/* ------------------------------------------------------------------ */
/* Reset: send initialisation messages to all MIDI channels             */
/* ------------------------------------------------------------------ */

void sra_reset(SraCore *sra, int full) {
    int i;
    SRABYTE m;
    FILE *f;
    /* Accompaniment channels only: SUBDRUM/DRUM are percussion, where a
       pitch-wheel reset is meaningless. */
    static const SRABYTE INIT_CH[] = {ACC1, ACC2, ACC3, ACC4,
                                      ACC5, ACC6, ACCBASS};

    for (i = 0; i < 16; i++) sra->prog[i][0] = 0xff;

    /* Pitch-wheel centre on accent channels */
    for (i = 0; i < (int)(sizeof(INIT_CH) / sizeof(INIT_CH[0])); i++) {
        sra_append(sra, 0xe0 | INIT_CH[i]);
        sra_append(sra, 0x00);
        sra_append(sra, 0x40);
    }

    if (full) return; /* abbreviated reset: pitch-wheel only */

    /* All Notes Off (CC #123 = 0) on all 16 MIDI channels */
    for (i = 0; i < 16; i++) {
        sra_append(sra, (SRABYTE)(0xb0 | i));
        sra_append(sra, 123);
        sra_append(sra, 0);
    }

    /* Volume (CC11) and reverb (CC91) for all parts */
    {
        static const struct { SRABYTE ch; SRABYTE vol; SRABYTE rev; } PARTS[] = {
            {LOWER,   127, 80 }, {MBASS,   127, 30 },
            {ACC1,    127, 60 }, {ACC2,    127, 60 },
            {ACC3,    127, 60 }, {ACC4,    127, 60 },
            {ACC5,    127, 60 }, {ACC6,    127, 60 },
            {ACCBASS, 127, 40 }, {DRUM,    127, 70 },
            {SUBDRUM, 127, 70 },
        };
        SRABYTE kch = (SRABYTE)sra->key_ch;
        sra_append(sra, 0xb0 | kch); sra_append(sra, 0x0b); sra_append(sra, 127);
        sra_append(sra, 0xb0 | kch); sra_append(sra, 91);   sra_append(sra, 90);
        sra_append(sra, 0xb0 | kch); sra_append(sra, 0x07); sra_append(sra, 127);

        sra->expr[kch] = 127;
        for (i = 0; i < (int)(sizeof(PARTS) / sizeof(PARTS[0])); i++) {
            sra->expr[PARTS[i].ch] = PARTS[i].vol;
            sra_append(sra, 0xb0 | PARTS[i].ch);
            sra_append(sra, 0x0b);
            sra_append(sra, PARTS[i].vol);
            sra_append(sra, 0xb0 | PARTS[i].ch);
            sra_append(sra, 91);
            sra_append(sra, PARTS[i].rev);
            sra_append(sra, 0xb0 | PARTS[i].ch);
            sra_append(sra, 0x07);
            sra_append(sra, 100);
        }
        /* Default patches: LOWER=49 (strings), MBASS=35 (fretless bass) */
        sra_append(sra, 0xc0 | LOWER); sra_append(sra, 49);
        sra_append(sra, 0xc0 | MBASS); sra_append(sra, 35);
    }

    /* Load optional init sysex from sra_init.hex */
    if ((f = fopen("sra_init.hex", "rb")) != NULL) {
        while (1) {
            m = (SRABYTE)fgetc(f);
            if (feof(f)) break;
            sra_append(sra, m);
        }
        fclose(f);
    }
}

/* ------------------------------------------------------------------ */
/* Session helpers                                                      */
/* ------------------------------------------------------------------ */

/* Is this channel's content "sustained tones" (e.g. Strings) - i.e. do
   its notes get carried across a measure boundary and re-voiced to the
   new chord, rather than simply re-struck?

   SRA format A keeps the original, hard-wired answer: ACC3 and ACC4
   are the sustained parts, every other channel is not.  Format A has
   no way to say anything else - the layout carries no per-channel
   attribute at all, so the two channel numbers ARE the convention.

   SRA format B answers per channel, from the style's own GCV markers:
   a channel is sustained exactly while its GCV is on.  stl2mid derives
   that from the source .STL track's ACV count, sty2mid from the CASM
   Retrigger Rule, so the arranger now follows what the style itself
   declares instead of assuming the .STL/.STY author put the sustained
   parts on ACC3/ACC4.  A format B style therefore can (and routinely
   does) have sustained content on ACC1/ACC2/ACC5/ACC6, and can have
   NON-sustained content on ACC3/ACC4. */
int sra_is_sustained(const SraCore *sra, SRABYTE status_or_channel) {
    SRABYTE ch = (SRABYTE)(status_or_channel & 0x0f);

    /* Only the six melodic accompaniment channels can ever be
       sustained tones; ACCBASS, DRUM, and SUBDRUM ignore GCV markers. */
    if (ch != ACC1 && ch != ACC2 && ch != ACC3 &&
        ch != ACC4 && ch != ACC5 && ch != ACC6) return 0;

    if (sra->style_format == SRA_FMT_B) return sra->gcv[ch] != SRA_GCV_OFF;
    return ch == ACC3 || ch == ACC4 || ch == ACC5 || ch == ACC6;
}

int sra_is_hold_sustained(const SraCore *sra, SRABYTE status_or_channel) {
    SRABYTE ch = (SRABYTE)(status_or_channel & 0x0f);
    if (ch != ACC1 && ch != ACC2 && ch != ACC3 &&
        ch != ACC4 && ch != ACC5 && ch != ACC6) return 0;
    if (sra->style_format == SRA_FMT_B) return sra->gcv[ch] == SRA_GCV_HOLD;
    return ch == ACC5 || ch == ACC6;
}

void sra_clear_session(SraCore *sra) {
    memset(sra->sty_ptr, 0, sizeof(sra->sty_ptr));
    memset(sra->sty_session_init, 0, sizeof(sra->sty_session_init));
    memset(sra->sty_session_note, 0, sizeof(sra->sty_session_note));
    memset(sra->gcv, 0, sizeof(sra->gcv));
    memset(sra->ntr, SRA_NTR_ROOT_TRANS, sizeof(sra->ntr));
    memset(sra->high_key, SRA_HIGHKEY_DEFAULT, sizeof(sra->high_key));
    memset(sra->acc_center, 60, sizeof(sra->acc_center));
    memset(sra->acc_span, 0xFF, sizeof(sra->acc_span));
}

void sra_make_session_init(SraCore *sra, long ind, int k, int s, int st) {
    SRABYTE last = sra->last_sty_msg;
    /* `(last & 0xc0) == 0xc0` (the test until 2026-11-27) is also true
       for 0xD0-0xDF and 0xE0-0xEF, so a Pitch Bend was being recorded
       as this channel's program number - and format B resets Pitch
       Bend at every bar head.  Same class of too-wide mask as
       sra_make_session_note()'s; see its own comment. */
    if ((last & 0xf0) == 0xc0) {
        sra->sty_session_init[k][s][st][last & 0x0f][2] = sra->style_buf[ind];
    } else if ((last & 0xb0) == 0xb0) {
        SRABYTE cc = sra->style_buf[ind - 1];
        if (cc == 0 || cc == 32)
            sra->sty_session_init[k][s][st][last & 0x0f][cc / 32] =
                sra->style_buf[ind];
    }
}

void sra_make_session_note(SraCore *sra, long ind) {
    SRABYTE last = sra->last_sty_msg;
    SRABYTE ch   = last & 0x0f;

    /* Track GCV while the style is being parsed, so the snapshot this
       function builds reflects the same per-channel sustained/not
       decision playback will make later.  The converters put the bar's
       GCV at the bar head, ahead of that bar's notes, so by the time a
       note of that bar reaches the test below the state is current. */
    if ((last & 0xf0) == 0xb0) {
        SRABYTE cc = sra->style_buf[ind - 1];
        if (cc == MIDI_CC_SRA_GCV) {
            sra->gcv[ch] = sra_decode_gcv(sra->style_buf[ind]);
            return;
        }
        if (cc == MIDI_CC_SRA_NTR) {
            sra->ntr[ch] = sra_decode_ntr(sra->style_buf[ind]);
            return;
        }
        if (cc == MIDI_CC_SRA_HIGHKEY) {
            sra->high_key[ch] = sra_decode_highkey(sra->style_buf[ind]);
            return;
        }
    }

    /* The mask was `(last & 0x90) == 0x90` until 2026-11-27, which is
       true for 0xB0-0xBF as well as 0x90-0x9F - so on a sustained
       channel every Control Change was also run through the note path,
       with the controller number read as a note and the controller
       value as a velocity.  Format A styles carry almost no CCs so it
       went unnoticed; format B carries a full CC block at every bar
       head on every channel, which made it matter. */
    /* 0x80 (real Note Off) counts as a note off exactly like 0x90 with
       velocity 0 - see sra_dump_sty()'s own comment for why that
       distinction mattered.  Voices are always keyed on the 0x9n form
       so that the status byte a note was stored under always matches
       the one its note off is looked up with. */
    if (((last & 0xf0) == 0x90 || (last & 0xf0) == 0x80) &&
        sra_is_sustained(sra, ch)) {
        SRABYTE cmd = (SRABYTE)(0x90 | ch);
        if ((last & 0xf0) == 0x90 && sra->style_buf[ind] != 0x00)
            sra_inc_voice(sra, cmd, sra->style_buf[ind - 1],
                          sra->style_buf[ind]);
        else
            sra_dec_voice(sra, cmd, sra->style_buf[ind - 1]);
    }
}

void sra_save_session_note(SraCore *sra, int k, int s, int st) {
    int i, j;
    for (i = 0, j = 0; i < MAXVOICE && j < (MAXVOICE / 2 - 1); i++) {
        if (sra->voice[i][0] != 0x00) {
            sra->sty_session_note[k][s][st][j][0] = sra->voice[i][0];
            sra->sty_session_note[k][s][st][j][1] = sra->voice[i][1];
            sra->sty_session_note[k][s][st][j][2] = sra->voice[i][2];
            j++;
        }
    }
}

/* ------------------------------------------------------------------ */
/* MoveCom: relocate CC/PC messages to start of their time slice        */
/* ------------------------------------------------------------------ */

void sra_move_com(SraCore *sra, long a, long b) {
    long i, j, start, end, n, last;
    SRABYTE data[MAXQUEUE];
    SRABYTE *buf = sra->style_buf;

    /* b indexes the last byte of the delta time closing this slice.  A
       delta above 127 takes two bytes and its first one has bit 7 set,
       so neither b nor b-1 can begin an event: scanning them would read
       a delta as a status byte and walk off the end of the buffer. */
    last = b - 2;

    for (i = a + 2; i <= last; i++) {
        SRABYTE type = buf[i] & 0xf0;
        if (type == 0xb0 || type == 0xc0) {
            n = (type == 0xb0) ? 3 : 2;
            start = i;
            i++;
            while (1) {
                i += n;
                if (i > b || buf[i - 1] != 0x00 || buf[i] >= 0x80) break;
            }
            end = i = i - 2;
            if (end - start >= (long)sizeof data) break;
            for (j = start; j <= end; j++) data[j - start] = buf[j];
            for (j = start - 2; j >= a + 1; j--)
                buf[j + (end - start + 2)] = buf[j];
            for (j = start; j <= end; j++)
                buf[j - start + a + 1] = data[j - start];
            buf[end - start + a + 2] = 0x00;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Style file loader                                                    */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Style byte source                                                    */
/* ------------------------------------------------------------------ */
/* A style may be a plain SMF (.mid, read as-is) or a Roland .STL /
   Yamaha .STY/.PRS, which is converted to SMF format 0 in memory first
   — the same pipeline as `stl2mid --sra 2` / `sty2mid --sra 2`:
   load -> *_to_smf_sra1() -> smf_to_format0() -> smf_save_memory().
   No intermediate file is ever written.  The parser below therefore
   reads from a byte buffer instead of a FILE*.                        */

typedef struct {
    const SRABYTE *buf;
    size_t         len;
    size_t         pos;
} SraByteReader;

/* Mirrors the fgetc() the parser used to call: once the data runs out
   it yields 0xff, which the parse loop already treats as end-of-style
   (a truncated file therefore still ends up as Error(6), as before). */
static int sra_getc(SraByteReader *r) {
    return (r->pos < r->len) ? (int)r->buf[r->pos++] : 0xff;
}

/* True once every byte of the style has been consumed. */
static int sra_at_end(const SraByteReader *r) {
    return r->pos >= r->len;
}

/* Standard SMF variable-length quantity, used only for the length field
   of the meta / SysEx events that are thrown away below.  Stops at the
   end of the data rather than running off it. */
static unsigned long sra_get_vlq(SraByteReader *r) {
    unsigned long v = 0;
    int i, b;
    for (i = 0; i < 4; i++) {
        if (sra_at_end(r)) break;
        b = sra_getc(r);
        v = (v << 7) | (unsigned long)(b & 0x7f);
        if (!(b & 0x80)) break;
    }
    return v;
}

/* Skip n bytes, clamped to the end of the data. */
static void sra_skip(SraByteReader *r, unsigned long n) {
    size_t left = sra_at_end(r) ? 0 : r->len - r->pos;
    r->pos += (n >= (unsigned long)left) ? left : (size_t)n;
}

/* Read one delta time in the style's own two-byte form (the same
   encoding the main loop decodes inline) and return its value.  Used
   for the delta that follows a discarded meta / SysEx event. */
static long sra_get_delta(SraByteReader *r) {
    int c = sra_getc(r);
    if (c >= 0x80) {
        int lo = sra_getc(r);
        return (long)(c - 128) * 128 + lo;
    }
    return (long)c;
}

/* Read a whole file into a malloc'd buffer.  Returns NULL if the file
   cannot be opened or read. */
static SRABYTE *sra_read_file(const char *path, size_t *out_len) {
    FILE    *f;
    long     size;
    SRABYTE *buf;

    if (!(f = fopen(path, "rb"))) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    if (!(buf = (SRABYTE *)malloc((size_t)size + 1))) { fclose(f); return NULL; }
    if (size > 0 && fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf); fclose(f); return NULL;
    }
    fclose(f);
    *out_len = (size_t)size;
    return buf;
}

/* Serialise an in-memory SMF to bytes and release it. */
static SRABYTE *sra_smf_to_bytes(smf_t *smf, size_t *out_len) {
    uint8_t     *bytes = NULL;
    size_t       len   = 0;
    smf_status_t st;

    st = smf_save_memory(smf, &bytes, &len);
    smf_free(smf);
    if (st != SMF_OK) { free(bytes); return NULL; }
    *out_len = len;
    return (SRABYTE *)bytes;
}

/* Candidate extensions / source-kind constants, used throughout. */
#define SRC_SMF 0
#define SRC_STL 1
#define SRC_STY 2

/* .STL bytes -> SMF format 0 (in-memory version). */
static SRABYTE *sra_convert_stl_mem(const SRABYTE *raw, size_t raw_len,
                                     size_t *out_len) {
    stl_status_t stl_st;
    smf_status_t smf_st;
    stl_file_t  *stl;
    smf_t       *smf, *merged;

    if (!(stl = stl_load_memory(raw, raw_len, &stl_st))) return NULL;
    smf = stl_to_smf_sra1(stl, &stl_st);
    stl_free(stl);
    if (!smf) return NULL;

    merged = smf_to_format0(smf, &smf_st);
    smf_free(smf);
    if (!merged) return NULL;

    return sra_smf_to_bytes(merged, out_len);
}

/* .STY/.PRS bytes -> SMF format 0 (in-memory version). */
static SRABYTE *sra_convert_sty_mem(const SRABYTE *raw, size_t raw_len,
                                     size_t *out_len) {
    sty_status_t sty_st;
    smf_status_t smf_st;
    sty_file_t  *sty;
    smf_t       *smf, *merged;

    if (!(sty = sty_load_memory(raw, raw_len, &sty_st))) return NULL;
    smf = sty_to_smf_sra1(sty, &smf_st);
    sty_free(sty);
    if (!smf) return NULL;

    merged = smf_to_format0(smf, &smf_st);
    smf_free(smf);
    if (!merged) return NULL;

    return sra_smf_to_bytes(merged, out_len);
}

/* .STL -> SMF format 0, via file path.  Delegates to the in-memory
   version so the conversion logic lives in one place. */
static SRABYTE *sra_convert_stl(const char *path, size_t *out_len) {
    size_t   raw_len;
    SRABYTE *raw    = sra_read_file(path, &raw_len);
    SRABYTE *result;
    if (!raw) return NULL;
    result = sra_convert_stl_mem(raw, raw_len, out_len);
    free(raw);
    return result;
}

/* .STY / .PRS -> SMF format 0, via file path.  Delegates to the in-memory
   version so the conversion logic lives in one place. */
static SRABYTE *sra_convert_sty(const char *path, size_t *out_len) {
    size_t   raw_len;
    SRABYTE *raw    = sra_read_file(path, &raw_len);
    SRABYTE *result;
    if (!raw) return NULL;
    result = sra_convert_sty_mem(raw, raw_len, out_len);
    free(raw);
    return result;
}

/* Given a raw byte buffer of `kind` (SRC_SMF / SRC_STL / SRC_STY),
   set *smf_buf / *smf_len to point at a valid SMF-format-0 block.
   If a conversion was needed, *owned is set to the allocated block
   that the caller must free(); otherwise *owned is NULL (the caller's
   buffer is used directly).  Returns 1 on success, 0 on failure. */
static int sra_prepare_smf_bytes(const SRABYTE *data, size_t len, int kind,
                                  const SRABYTE **smf_buf, size_t *smf_len,
                                  SRABYTE **owned) {
    *owned = NULL;
    if (kind == SRC_SMF) {
        *smf_buf = data;
        *smf_len = len;
        return 1;
    }
    if (kind == SRC_STL)
        *owned = sra_convert_stl_mem(data, len, smf_len);
    else
        *owned = sra_convert_sty_mem(data, len, smf_len);
    if (!*owned) return 0;
    *smf_buf = *owned;
    return 1;
}

/* Candidate extensions, in priority order: a plain SMF first, then the
   two arranger formats.  The upper-case spellings matter on
   case-sensitive filesystems, where style36.STL would otherwise be
   invisible. */
static const struct { const char *ext; int kind; } STYLE_SOURCES[] = {
    { "mid", SRC_SMF }, { "MID", SRC_SMF },
    { "stl", SRC_STL }, { "STL", SRC_STL },
    { "sty", SRC_STY }, { "STY", SRC_STY },
    { "prs", SRC_STY }, { "PRS", SRC_STY }
};
#define STYLE_SOURCE_COUNT \
    (int)(sizeof(STYLE_SOURCES) / sizeof(STYLE_SOURCES[0]))

/* Find styleN.* and hand back its SMF bytes.  sra->style_name is left
   holding the name that was used.  Returns 0 on success, or the error
   code to report: 1 = no candidate exists, 2 = a candidate exists but
   could not be read or converted. */
static int sra_open_style(SraCore *sra, int style_num,
                          SRABYTE **out_buf, size_t *out_len) {
    int   i;
    FILE *probe;

    for (i = 0; i < STYLE_SOURCE_COUNT; i++) {
        sprintf(sra->style_name, "style%d.%s", style_num,
                STYLE_SOURCES[i].ext);

        if (!(probe = fopen(sra->style_name, "rb"))) continue;
        fclose(probe);

        switch (STYLE_SOURCES[i].kind) {
        case SRC_SMF: *out_buf = sra_read_file(sra->style_name, out_len);   break;
        case SRC_STL: *out_buf = sra_convert_stl(sra->style_name, out_len); break;
        default:      *out_buf = sra_convert_sty(sra->style_name, out_len); break;
        }
        /* The file is there; if it did not yield usable SMF bytes that
           is a format error, not a missing style. */
        return *out_buf ? 0 : 2;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Format detection                                                     */
/* ------------------------------------------------------------------ */
/* Format B is tested first because its signature is strong: six anchor
   bytes (FF 7F 2D "SRA"), a payload length that must be exactly 45, a
   position that must be tick 0, and 21 values that must be in range.
   Format A's test is a two-byte marker scanned out of the raw stream,
   which can and does collide with ordinary SMF bytes - an MTrk length
   whose low byte is 0x90 followed by a zero delta produces 90 00, and
   so does a delta time of 2048 (its variable-length encoding is
   literally 90 00).  Testing A first would let such a file be taken
   for a format A style; testing B first cannot.                       */

static unsigned sra_rd_be16(const SRABYTE *p) {
    return (unsigned)((p[0] << 8) | p[1]);
}

/* Variable-length quantity read straight out of a buffer. */
static unsigned long sra_buf_vlq(const SRABYTE *d, size_t len,
                                 size_t *pos, int *ok) {
    unsigned long v = 0;
    int i;
    for (i = 0; i < 4; i++) {
        if (*pos >= len) { *ok = 0; return v; }
        v = (v << 7) | (unsigned long)(d[*pos] & 0x7f);
        if (!(d[(*pos)++] & 0x80)) return v;
    }
    return v;
}

/* Walk the first MTrk's events while the running tick is still 0,
   looking for the SRA metadata block.  Returns 1 and fills *out when
   the file is a format B style; 0 otherwise.  *out->body_pos / body_tick
   are left pointing at the first event that is not part of the tick-0
   meta block, which is where the style body starts. */
static int sra_detect_format_b(const SRABYTE *d, size_t len, SraFormatB *out) {
    size_t p;
    long   tick = 0;
    int    ok = 1, found = 0;
    SRABYTE running = 0;

    if (len < 22) return 0;
    if (d[0] != 'M' || d[1] != 'T' || d[2] != 'h' || d[3] != 'd') return 0;
    if (sra_rd_be16(d + 4) != 0 || sra_rd_be16(d + 6) != 6)       return 0;

    /* MThd: [0..3]="MThd" [4..7]=6 [8..9]=format [10..11]=ntrks
       [12..13]=division */
    out->smf_format = (int)sra_rd_be16(d + 8);
    out->division   = (long)sra_rd_be16(d + 12);

    /* First track chunk. */
    p = 14;
    if (p + 8 > len) return 0;
    if (d[p] != 'M' || d[p+1] != 'T' || d[p+2] != 'r' || d[p+3] != 'k') return 0;
    p += 8;

    while (p < len) {
        size_t   evt_start = p;
        unsigned long dt = sra_buf_vlq(d, len, &p, &ok);
        if (!ok) return 0;
        tick += (long)dt;
        if (tick != 0) {               /* past the tick-0 block */
            out->body_pos  = evt_start;
            out->body_tick = tick;
            return found;
        }
        if (p >= len) return 0;

        if (d[p] == 0xff) {            /* meta event */
            SRABYTE type;
            unsigned long mlen;
            if (p + 2 > len) return 0;
            type = d[p + 1];
            p += 2;
            mlen = sra_buf_vlq(d, len, &p, &ok);
            if (!ok || p + mlen > len) return 0;
            if (type == 0x7f && mlen == SRA_B_PAYLOAD_LEN &&
                d[p] == 'S' && d[p+1] == 'R' && d[p+2] == 'A') {
                int i;
                out->tempo_bpm     = (int)sra_rd_be16(d + p + 3);
                out->note_value    = (int)sra_rd_be16(d + p + 5);
                out->beats_per_bar = (int)sra_rd_be16(d + p + 7);
                for (i = 0; i < SRA_B_SLOT_COUNT; i++)
                    out->slot[i] = (int)sra_rd_be16(d + p + 9 + 2 * i);
                found = 1;
            }
            p += (size_t)mlen;
            if (type == 0x2f) return 0;          /* track ended at tick 0 */
        } else if (d[p] == 0xf0 || d[p] == 0xf7) {
            unsigned long slen;
            p += 1;
            slen = sra_buf_vlq(d, len, &p, &ok);
            if (!ok || p + slen > len) return 0;
            p += (size_t)slen;
        } else {                        /* channel message */
            SRABYTE st = d[p];
            if (st >= 0x80) { running = st; p += 1; }
            else            { st = running; if (!st) return 0; }
            p += ((st & 0xf0) == 0xc0 || (st & 0xf0) == 0xd0) ? 1 : 2;
            if (p > len) return 0;
        }
    }
    return 0;
}

/* One group of six slots maps onto the engine's six sessions; missing
   Group 1 base slots (IntroA/MainA/FillA/EndingA == 0) are synthesized
   as a silent 1-bar segment after the SMF stream is parsed. */
static int sra_format_b_group_ok(const SraFormatB *b, int base) {
    if (b->slot[base + SRA_B_INTRO_A]  < 0 ||
        b->slot[base + SRA_B_INTRO_A]  > MAXBARS) return 0;
    if (b->slot[base + SRA_B_MAIN_A]   < 0 ||
        b->slot[base + SRA_B_MAIN_A]   > MAXBARS) return 0;
    if (b->slot[base + SRA_B_FILL_A]   < 0 ||
        b->slot[base + SRA_B_FILL_A]   > MAXBARS) return 0;
    if (b->slot[base + SRA_B_FILL_B]   < 0 ||
        b->slot[base + SRA_B_FILL_B]   > MAXBARS) return 0;
    if (b->slot[base + SRA_B_ENDING_A] < 0 ||
        b->slot[base + SRA_B_ENDING_A] > MAXBARS) return 0;
    return 1;
}

/* Sanity-check what the metadata claims, beyond the tag matching.
   Both Format A and Format B require Group 1 (slots 0..5: IntroA..EndingA)
   to be complete and valid; slots 6..17 are optional (0 = absent). */
static int sra_format_b_usable(const SraFormatB *b) {
    int i;
    if (b->smf_format != 0)                      return 0;  /* needs format 0 */
    if (b->division < 24 || b->division > 15360) return 0;
    if (b->tempo_bpm < 10 || b->tempo_bpm > 250) return 0;
    if (b->note_value != 2 && b->note_value != 4 &&
        b->note_value != 8 && b->note_value != 16) return 0;
    if (b->beats_per_bar < 1 || b->beats_per_bar > MAXBEATS) return 0;

    /* All 18 slots must fit the MAXBARS table dimension (0 = absent). */
    for (i = 0; i < SRA_B_SLOT_COUNT; i++) {
        if (b->slot[i] < 0 || b->slot[i] > MAXBARS) return 0;
    }
    /* Group 1 (slots 0..5) must fit the engine's 6-session model. */
    if (!sra_format_b_group_ok(b, 0)) return 0;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Style rollback snapshot                                              */
/* ------------------------------------------------------------------ */

/* Copy the currently loaded style (buffer + all derived metadata) into
   the snapshot.  No-op when the snapshot could not be allocated. */
void sra_style_backup_save(SraCore *sra) {
#if SRA_STYLE_LOAD_BACKUP
    SraStyleBackup *b = sra->backup;
    if (!b || !sra->backup_valid) return;

    b->tempo        = sra->tempo;
    b->beat         = sra->beat;
    b->il           = sra->il;
    b->ml           = sra->ml;
    b->el           = sra->el;
    b->note_value   = sra->note_value;
    b->last_sty_msg = sra->last_sty_msg;
    b->t_time       = sra->t_time;
    b->a_time       = sra->a_time;
    b->b_time       = sra->b_time;
    memcpy(b->style_name,       sra->style_name,       sizeof(b->style_name));
    memcpy(b->session_bars,     sra->session_bars,     sizeof(b->session_bars));
    memcpy(b->session_map,      sra->session_map,      sizeof(b->session_map));
    memcpy(b->sty_ptr,          sra->sty_ptr,          sizeof(b->sty_ptr));
    memcpy(b->sty_session_init, sra->sty_session_init, sizeof(b->sty_session_init));
    memcpy(b->sty_session_note, sra->sty_session_note, sizeof(b->sty_session_note));
    memcpy(b->style_buf,        sra->style_buf,        STYLESIZE);
    b->style_format = sra->style_format;
    memcpy(b->gcv,              sra->gcv,              sizeof(b->gcv));
    memcpy(b->ntr,              sra->ntr,              sizeof(b->ntr));
    memcpy(b->high_key,         sra->high_key,         sizeof(b->high_key));
    memcpy(b->acc_center,       sra->acc_center,       sizeof(b->acc_center));
    memcpy(b->acc_span,         sra->acc_span,         sizeof(b->acc_span));
#else
    (void)sra;
#endif
}

/* Put the snapshot back.  Returns 1 if a style was actually restored,
   0 if there was nothing to restore (no snapshot, or no style has been
   loaded successfully yet).  `wait` is not recomputed because a failed
   load never reaches sra_set_clock(). */
int sra_style_backup_restore(SraCore *sra) {
#if SRA_STYLE_LOAD_BACKUP
    const SraStyleBackup *b = sra->backup;
    if (!b || !sra->backup_valid) return 0;

    sra->tempo        = b->tempo;
    sra->beat         = b->beat;
    sra->il           = b->il;
    sra->ml           = b->ml;
    sra->el           = b->el;
    sra->note_value   = b->note_value;
    sra->last_sty_msg = b->last_sty_msg;
    sra->t_time       = b->t_time;
    sra->a_time       = b->a_time;
    sra->b_time       = b->b_time;
    memcpy(sra->style_name,       b->style_name,       sizeof(sra->style_name));
    memcpy(sra->session_bars,     b->session_bars,     sizeof(sra->session_bars));
    memcpy(sra->session_map,      b->session_map,      sizeof(sra->session_map));
    memcpy(sra->sty_ptr,          b->sty_ptr,          sizeof(sra->sty_ptr));
    memcpy(sra->sty_session_init, b->sty_session_init, sizeof(sra->sty_session_init));
    memcpy(sra->sty_session_note, b->sty_session_note, sizeof(sra->sty_session_note));
    sra->style_format = b->style_format;
    memcpy(sra->gcv,              b->gcv,              sizeof(sra->gcv));
    memcpy(sra->ntr,              b->ntr,              sizeof(sra->ntr));
    memcpy(sra->high_key,         b->high_key,         sizeof(sra->high_key));
    memcpy(sra->acc_center,       b->acc_center,       sizeof(sra->acc_center));
    memcpy(sra->acc_span,         b->acc_span,         sizeof(sra->acc_span));
    memcpy(sra->style_buf,        b->style_buf,        STYLESIZE);
    return 1;
#else
    /* Backup disabled: clear the partial style and stop playback so a
       subsequent valid style load is required before playing again. */
    if (sra->start_f) {
        sra_chord_off(sra);
        sra->key_on_count = 0;
        sra_all_note_off(sra);
        sra_reset(sra, 0);
        if (sra->clock_f) sra_append(sra, 0xfc);
        sra->start_f = 0;
    }
    sra->sync_f = sra->ief = sra->fill_f = 0;
    sra->pending_main_slot = -1;
    sra->pending_ending_slot = -1;
    sra->pending_ie_level = -1;
    sra_clear_session(sra);
    sra->style_format = SRA_FMT_UNKNOWN;
    sra->style_loaded = 0;
    sra->backup_valid = 0;
    strcpy(sra->style_name, "");
    return 0;
#endif
}

/* ------------------------------------------------------------------ */
/* Style loading                                                        */
/* ------------------------------------------------------------------ */

/* Group-by-group slot layout in the SMF stream.  Each group runs across
   all MAXKIND chord types (Major, minor, 7th) before the next group
   begins.  Format A has only one 6-slot group; format B has six groups
   covering all 18 slots (matching both stl.c and sty.c). */
typedef struct {
    SRABYTE slots[6];
    int     count;
} SraSlotGroup;

static const SraSlotGroup SRA_FMT_A_GROUPS[1] = {
    { { 0, 1, 2, 3, 4, 5 }, 6 }
};

static const SraSlotGroup SRA_FMT_B_GROUPS[6] = {
    { {  0,  1,  2,  3,  4,  5 }, 6 }, /* IntroA, MainA, FillInA, MainB, FillInB, EndingA */
    { {  6,  7,  8,  9, 10, 11 }, 6 }, /* IntroB, MainC, FillInC, MainD, FillInD, EndingB */
    { { 12, 13,  0,  0,  0,  0 }, 2 }, /* IntroC, EndingC */
    { { 14, 15,  0,  0,  0,  0 }, 2 }, /* IntroD, EndingD */
    { { 16,  0,  0,  0,  0,  0 }, 1 }, /* FillInE */
    { { 17,  0,  0,  0,  0,  0 }, 1 }  /* Break */
};

typedef struct {
    const SraSlotGroup *groups;
    int num_groups;
    int grp;
    int kind;
    int gpos;
    int slot;
    int bar;
} SraParseCursor;

/* Find the first or next non-empty segment (session_bars[slot] > 0)
   starting from (cur->grp, cur->kind, cur->gpos).  Returns 1 if found,
   or 0 once all groups have been exhausted. */
static int sra_seek_nonempty_slot(const SraCore *sra, SraParseCursor *cur) {
    while (cur->grp < cur->num_groups) {
        int count = cur->groups[cur->grp].count;
        while (cur->kind < MAXKIND) {
            while (cur->gpos < count) {
                int slot = (int)cur->groups[cur->grp].slots[cur->gpos];
                if (sra->session_bars[slot] > 0) {
                    cur->slot = slot;
                    cur->bar  = 0;
                    return 1;
                }
                cur->gpos++;
            }
            cur->gpos = 0;
            cur->kind++;
        }
        cur->kind = 0;
        cur->grp++;
    }
    return 0;
}

/* True when the parse cursor is already positioned on the very last bar
   of the final non-empty segment.  Format A files (like style0.mid)
   commonly end their final Ending bar with FF 2F before reaching
   t_time, which the original loader accepted as a complete load. */
static int sra_at_final_bar(const SraCore *sra, const SraParseCursor *cur) {
    SraParseCursor next = *cur;
    if (sra->a_time == 0) return 0;
    if (cur->bar != (int)sra->session_bars[cur->slot] - 1) return 0;
    next.gpos++;
    return !sra_seek_nonempty_slot(sra, &next);
}

/* Auto-detect whether an in-memory style stream is SMF (.mid), Roland
   .STL, or Yamaha .STY/.PRS.  Returns SRC_SMF, SRC_STL, SRC_STY, or -1
   if the header does not match any supported format. */
static int sra_detect_memory_source(const SRABYTE *buf, size_t len) {
    if (len >= 2 && ((buf[0] == 'G' && buf[1] == '8') ||
                     (buf[0] == 'E' && buf[1] == 'V')))
        return SRC_STL;

    if (len >= 14 && memcmp(buf, "MThd", 4) == 0) {
        SraFormatB fb;
        size_t pos;
        unsigned long hdr_len;

        if (sra_detect_format_b(buf, len, &fb))
            return SRC_SMF;

        hdr_len = ((unsigned long)buf[4] << 24) | ((unsigned long)buf[5] << 16) |
                  ((unsigned long)buf[6] << 8)  | (unsigned long)buf[7];
        if (hdr_len <= len - 8) {
            pos = 8 + (size_t)hdr_len;
            while (pos + 8 <= len) {
                unsigned long clen =
                    ((unsigned long)buf[pos + 4] << 24) |
                    ((unsigned long)buf[pos + 5] << 16) |
                    ((unsigned long)buf[pos + 6] << 8)  |
                    (unsigned long)buf[pos + 7];
                if (memcmp(buf + pos, "CASM", 4) == 0 ||
                    memcmp(buf + pos, "OTSc", 4) == 0 ||
                    memcmp(buf + pos, "FNRc", 4) == 0 ||
                    memcmp(buf + pos, "MHhd", 4) == 0)
                    return SRC_STY;
                if (clen > len - (pos + 8)) break;
                pos += 8 + (size_t)clen;
            }
        }
        return SRC_SMF;
    }

    return -1;
}

/* Parse an SMF format 0 style buffer (already converted if from .STL/.STY)
   into `sra`.  Assumes the caller has already called sra_style_backup_save().
   On any failure, restores the previous style and calls sra_do_error(). */
static int sra_load_smf_buffer(SraCore *sra, const SRABYTE *data, size_t data_len) {
    SRABYTE c;
    int     i;
    long    index_h = -1, index_n = -1;
    SraByteReader rd;
    SraStyleFormat fmt = SRA_FMT_UNKNOWN;
    SraFormatB    fb;
    SraParseCursor cur;
    int           completed = 0;
    long          pending_delta = 0;  /* time carried over from discarded
                                         meta / SysEx events */
    SRABYTE       prev_voice[MAXVOICE][3];
    int           prev_voice_count = sra->voice_count;
    unsigned long note_sum[16];
    unsigned long note_cnt[16];
    SRABYTE       note_min[16];
    SRABYTE       note_max[16];

    memset(note_sum, 0, sizeof(note_sum));
    memset(note_cnt, 0, sizeof(note_cnt));
    memset(note_min, 127, sizeof(note_min));
    memset(note_max, 0, sizeof(note_max));
    memcpy(prev_voice, sra->voice, sizeof(prev_voice));

    rd.buf = data;
    rd.len = data_len;
    rd.pos = 0;

    /* ---------------------------------------------------------------- */
    /* Format detection: B first, then A - see sra_detect_format_b()     */
    /* ---------------------------------------------------------------- */
    memset(&fb, 0, sizeof fb);
    if (sra_detect_format_b(data, data_len, &fb)) {
        if (!sra_format_b_usable(&fb)) {
            sra_style_backup_restore(sra);
            sra_do_error(sra, 3); return 0;
        }
        fmt = SRA_FMT_B;

        sra->tempo = (SRABYTE)fb.tempo_bpm;   /* already BPM, not halved */
        sra->beat  = (SRABYTE)fb.beats_per_bar;
        sra->note_value = (SRABYTE)fb.note_value;
        sra->t_time = fb.division * 4 / (long)fb.note_value *
                      (long)fb.beats_per_bar;

        /* The body starts after a leading blank bar (the converters'
           PAD_LEADING_BLANK_BAR).  Format A has exactly the same gap
           and spends it reading t_time out of it; here t_time is
           already known, so the gap is simply consumed. */
        rd.pos = fb.body_pos;
        (void)sra_get_delta(&rd);
    }

    if (fmt != SRA_FMT_B) {
    /* ---------------------------------------------------------------- */
    /* Format A: scan for the 0x90 0x00 header marker                    */
    /* ---------------------------------------------------------------- */
    fmt = SRA_FMT_A;
    sra->note_value = 4;   /* format A has no denominator field */
    for (i = 0; i < 512; i++) {
        c = (SRABYTE)sra_getc(&rd);
        if (c == (SRABYTE)0x90 && (c = (SRABYTE)sra_getc(&rd)) == 0x00) break;
    }
    if (i == 512) { sra_style_backup_restore(sra); sra_do_error(sra, 2); return 0; }

    sra->tempo = (SRABYTE)sra_getc(&rd); sra->tempo *= 2;
    for (i = 0; i < 5; i++) sra_getc(&rd);
    sra->beat = (SRABYTE)sra_getc(&rd);
    for (i = 0; i < 5; i++) sra_getc(&rd);
    sra->il   = (SRABYTE)sra_getc(&rd);
    for (i = 0; i < 5; i++) sra_getc(&rd);
    sra->ml   = (SRABYTE)sra_getc(&rd);
    for (i = 0; i < 5; i++) sra_getc(&rd);
    sra->el   = (SRABYTE)sra_getc(&rd);

    if (sra->tempo < 20  || sra->tempo > 250) { sra_style_backup_restore(sra); sra_do_error(sra, 3); return 0; }
    if (sra->beat < 1 || sra->beat > MAXBEATS) { sra_style_backup_restore(sra); sra_do_error(sra, 3); return 0; }
    if (sra->il < 1 || sra->il > MAXBARS) { sra_style_backup_restore(sra); sra_do_error(sra, 3); return 0; }
    if (sra->ml < 1 || sra->ml > MAXBARS) { sra_style_backup_restore(sra); sra_do_error(sra, 3); return 0; }
    if (sra->el < 1 || sra->el > MAXBARS) { sra_style_backup_restore(sra); sra_do_error(sra, 3); return 0; }

    for (i = 0; i < 3; i++) sra_getc(&rd);
    c = (SRABYTE)sra_getc(&rd);
    sra->t_time = (c >= 0x80) ? (long)(c - 128) * 128 + sra_getc(&rd) : (long)c;
    }   /* end of format A header */

    /* Published before the parse loop runs: sra_make_session_note()
       consults it (via sra_is_sustained()) while building this style's
       own per-measure voice snapshots.  A failed load restores the
       previous value along with everything else - see
       sra_style_backup_save()/_restore(). */
    sra->style_format = fmt;

    memset(sra->session_bars, 0, sizeof(sra->session_bars));
    if (fmt == SRA_FMT_B) {
        for (i = 0; i < SRA_B_SLOT_COUNT; i++)
            sra->session_bars[i] = (SRABYTE)fb.slot[i];
        /* Prefer Group 2 (slots 6..11) for each default session; fall back
           to Group 1 (slots 0..5) for any slot absent in Group 2. */
        for (i = 0; i < 6; i++) {
            int g2 = SRA_B_GROUP_BASE + i;
            sra->session_map[i] = (sra->session_bars[g2] > 0)
                                ? (SRABYTE)g2 : (SRABYTE)i;
        }
        if (sra->session_bars[sra->session_map[3]] == 0) {
            sra->session_map[3] = 1;
        }
        if (sra->session_bars[sra->session_map[4]] == 0) {
            sra->session_map[4] = 2;
        }
        sra->il = sra->session_bars[sra->session_map[0]];
        sra->ml = sra->session_bars[sra->session_map[1]];
        sra->el = sra->session_bars[sra->session_map[5]];
    } else {
        sra->session_bars[0] = sra->il;
        sra->session_bars[1] = sra->ml;
        sra->session_bars[2] = 1;
        sra->session_bars[3] = sra->ml;
        sra->session_bars[4] = 1;
        sra->session_bars[5] = sra->el;
        for (i = 0; i < 6; i++)
            sra->session_map[i] = (SRABYTE)i;
    }

    sra->a_time = 0;
    sra->pending_main_slot = -1;
    sra->pending_ending_slot = -1;
    sra->pending_ie_level = -1;
    sra_clear_session(sra);

    memset(&cur, 0, sizeof(cur));
    cur.groups     = (fmt == SRA_FMT_B) ? SRA_FMT_B_GROUPS : SRA_FMT_A_GROUPS;
    cur.num_groups = (fmt == SRA_FMT_B) ? 6 : 1;
    if (!sra_seek_nonempty_slot(sra, &cur)) {
        sra_style_backup_restore(sra); sra_do_error(sra, 6); return 0;
    }
    sra->sty_ptr[cur.kind][cur.slot][0] = 0;

    /* Parse all non-empty groups sequentially into style_buf.  Meta
       events and SysEx carry nothing the engine uses, and 0xFF collides
       with the style's own end marker, so they are discarded
       unconditionally - only End of Track (FF 2F) terminates the stream.
       The time a discarded event would have occupied is carried in
       pending_delta and folded into the next real event's delta, so a
       bar's total length is preserved. */
    for (;;) {
        SRABYTE delta;

        if (sra_at_end(&rd)) break;       /* data exhausted */
        c = (SRABYTE)sra_getc(&rd);

        if (c == (SRABYTE)0xff) {         /* meta event */
            SRABYTE meta_type = (SRABYTE)sra_getc(&rd);
            if (meta_type == 0x2f) break; /* End of Track = end of style */
            sra_skip(&rd, sra_get_vlq(&rd));
            pending_delta += sra_get_delta(&rd);
            continue;
        }
        if (c == (SRABYTE)0xf0 || c == (SRABYTE)0xf7) {   /* SysEx */
            sra_skip(&rd, sra_get_vlq(&rd));
            pending_delta += sra_get_delta(&rd);
            continue;
        }

        if (c >= 0x80) {
            sra->style_buf[++index_n] = sra->last_sty_msg = c;
            c = (SRABYTE)sra_getc(&rd);
        }
        if (index_h == index_n)
            sra->style_buf[++index_n] = sra->last_sty_msg;
        sra->style_buf[++index_n] = c;

        {
            SRABYTE ch = sra->last_sty_msg & 0x0f;
            if (ch != ACC1 && ch != ACC2 && ch != ACC3 && ch != ACC4 &&
                ch != ACC5 && ch != ACC6 &&
                ch != ACCBASS && ch != DRUM && ch != SUBDRUM) {
                sra_style_backup_restore(sra); sra_do_error(sra, 4); return 0;
            }
        }
        if (sra->last_sty_msg <= (SRABYTE)0xbf ||
            sra->last_sty_msg >= (SRABYTE)0xe0)
            sra->style_buf[++index_n] = (SRABYTE)sra_getc(&rd);

        if (index_n > (STYLESIZE - 10)) {
            sra_style_backup_restore(sra); sra_do_error(sra, 7); return 0;
        }
        sra_make_session_note(sra, index_n);
        sra_make_session_init(sra, index_n, cur.kind, cur.slot, cur.bar);
        if ((sra->last_sty_msg & 0xf0) == 0x90 && sra->style_buf[index_n] != 0x00) {
            SRABYTE ch = sra->last_sty_msg & 0x0f;
            SRABYTE pitch = sra->style_buf[index_n - 1] & 0x7f;
            note_sum[ch] += pitch;
            note_cnt[ch]++;
            if (pitch < note_min[ch]) note_min[ch] = pitch;
            if (pitch > note_max[ch]) note_max[ch] = pitch;
        }

        delta = (SRABYTE)sra_getc(&rd);
        if (delta >= 0x80) {
            SRABYTE hi = delta;
            delta = (SRABYTE)sra_getc(&rd);
            sra->b_time = (long)(hi - 128) * 128 + delta;
            if (pending_delta == 0) {
                sra->style_buf[++index_n] = hi;
                sra->style_buf[++index_n] = delta;
            }
        } else {
            sra->b_time = (long)delta;
            if (pending_delta == 0) sra->style_buf[++index_n] = delta;
        }
        /* Nothing was discarded: the bytes just read were written back
           verbatim above, so a style with no meta / SysEx produces a
           byte-for-byte identical buffer to before this change. */
        if (pending_delta != 0) {
            sra->b_time += pending_delta;
            pending_delta = 0;
            if (sra->b_time > 16383) {   /* beyond the two-byte form */
                sra_style_backup_restore(sra);
                sra_do_error(sra, 2); return 0;
            }
            if (sra->b_time > 127) {
                sra->style_buf[++index_n] =
                    (SRABYTE)(128 + sra->b_time / 128);
                sra->style_buf[++index_n] = (SRABYTE)(sra->b_time % 128);
            } else {
                sra->style_buf[++index_n] = (SRABYTE)sra->b_time;
            }
        }

        if (sra->b_time) {
            sra_move_com(sra, index_h, index_n);
            index_h = index_n;
        }
        sra->a_time += sra->b_time;
        if (sra->a_time > sra->t_time) { sra_style_backup_restore(sra); sra_do_error(sra, 5); return 0; }

        if (sra->a_time == sra->t_time) {
            sra_save_session_note(sra, cur.kind, cur.slot, cur.bar);
            sra->a_time = 0;

            if (cur.bar + 1 < (int)sra->session_bars[cur.slot]) {
                cur.bar++;
            } else {
                /* Each (chord kind, slot) segment is an independent
                   musical unit, so the voice table must not carry
                   across a segment boundary.  Notes held across a BAR
                   line within one segment still persist. */
                int v;
                for (v = 0; v < MAXVOICE; v++) sra->voice[v][0] = 0x00;
                sra->voice_count = 0;

                cur.gpos++;
                if (!sra_seek_nonempty_slot(sra, &cur)) {
                    completed = 1;
                    break;
                }
            }

            sra->sty_ptr[cur.kind][cur.slot][cur.bar] = index_n + 1;
        }
    }

    if (!completed && !sra_at_final_bar(sra, &cur)) {
        sra_style_backup_restore(sra); sra_do_error(sra, 6); return 0;
    }

    sra->style_buf[++index_n] = 0xff;

    /* Synthesize a silent 1-bar placeholder (pointing at the 0xff
       sentinel) for any missing Group 1 base slot (IntroA/MainA/
       FillA/EndingA == 0), while leaving all B/C/D slots at 0 so their
       normal fallback chains remain unchanged. */
    if (fmt == SRA_FMT_B) {
        static const int base_slots[4] = {
            SRA_B_INTRO_A, SRA_B_MAIN_A, SRA_B_FILL_A, SRA_B_ENDING_A
        };
        int si, k;
        for (si = 0; si < 4; si++) {
            int slot = base_slots[si];
            if (sra->session_bars[slot] == 0) {
                sra->session_bars[slot] = 1;
                for (k = 0; k < MAXKIND; k++)
                    sra->sty_ptr[k][slot][0] = index_n;
            }
        }
        sra->il = sra->session_bars[sra->session_map[0]];
        sra->ml = sra->session_bars[sra->session_map[1]];
        sra->el = sra->session_bars[sra->session_map[5]];
    }

    for (i = 0; i < 16; i++) {
        if (note_cnt[i] > 0) {
            sra->acc_center[i] = (SRABYTE)(note_sum[i] / note_cnt[i]);
            sra->acc_span[i]   = (SRABYTE)(note_max[i] - note_min[i]);
        } else {
            sra->acc_center[i] = 60;
            sra->acc_span[i]   = 0xFF;
        }
    }

    for (i = 0; i < MAXVOICE; i++) sra->voice[i][0] = 0x00;
    sra->voice_count = 0;
    sra_set_clock(sra);
    sra_update_beat_str(sra);
    if (sra->cb.on_time_sig) sra->cb.on_time_sig(sra, sra->cb.userdata);
    if (sra->start_f) {
        /* Restore the previous style's active voice snapshot so
           sra_all_note_off() actually emits Note Off for every note
           that was sounding before the style switch. */
        memcpy(sra->voice, prev_voice, sizeof(prev_voice));
        sra->voice_count = prev_voice_count;
        sra_all_note_off(sra);
        sra->sty_index = -1;
        sra->active_chord_k = sra->chord_k;
        sra->a_time = sra->b_time = 0;
        sra->last_chord_grid = -1;
        sra->session = 1;
        sra->session_time = 0;
    }
    sra->var_f = sra->sync_f = sra->ief = 0;
    sra->backup_valid = 1;   /* a complete style is now loaded */
    sra->style_loaded = 1;
    return 1;
}

/* Load style number N.  The first of styleN.mid / styleN.stl /
   styleN.sty / styleN.prs that exists is used; .stl and .sty/.prs are
   converted to SMF format 0 in memory first (see sra_open_style()).
   Returns 1 on success, 0 on failure; every failure path reports its
   own code through sra_do_error() and rolls the previous style back,
   so a bad style file no longer disturbs playback (and no longer
   terminates the process, as it did before 4.06). */
int sra_load_style(SraCore *sra, int style_num) {
    SRABYTE *data = NULL;
    size_t   data_len = 0;
    int      open_err;
    int      ok;

    sra_style_backup_save(sra);

    if ((open_err = sra_open_style(sra, style_num, &data, &data_len)) != 0) {
        sra_style_backup_restore(sra);
        sra_do_error(sra, open_err);
        return 0;
    }

    ok = sra_load_smf_buffer(sra, data, data_len);
    free(data);
    return ok;
}

/* Load style from a caller-provided memory buffer (.mid, .stl, or
   .sty/.prs).  Returns 1 on success, 0 on failure with rollback. */
int sra_load_style_memory(SraCore *sra, const void *data, size_t len,
                          SraStyleSource src_type) {
    int            kind;
    const SRABYTE *smf_buf = NULL;
    SRABYTE       *owned = NULL;
    size_t         smf_len = 0;
    int            ok;

    if (!sra) return 0;

    sra_style_backup_save(sra);

    if (!data || len == 0) {
        sra_style_backup_restore(sra);
        sra_do_error(sra, 1);
        return 0;
    }

    switch (src_type) {
    case SRA_SRC_AUTO:
        kind = sra_detect_memory_source((const SRABYTE *)data, len);
        break;
    case SRA_SRC_MID: kind = SRC_SMF; break;
    case SRA_SRC_STL: kind = SRC_STL; break;
    case SRA_SRC_STY: kind = SRC_STY; break;
    default:          kind = -1;      break;
    }

    if (kind < 0) {
        sra_style_backup_restore(sra);
        sra_do_error(sra, 2);
        return 0;
    }

    strcpy(sra->style_name,
           (kind == SRC_STL) ? "<mem.stl>" :
           (kind == SRC_STY) ? "<mem.sty>" : "<mem.mid>");

    if (!sra_prepare_smf_bytes((const SRABYTE *)data, len, kind,
                               &smf_buf, &smf_len, &owned)) {
        sra_style_backup_restore(sra);
        sra_do_error(sra, 2);
        return 0;
    }

    ok = sra_load_smf_buffer(sra, smf_buf, smf_len);
    free(owned);
    return ok;
}
