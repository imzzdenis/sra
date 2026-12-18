/*
 * sty.c - see sty.h for the format write-up and the scope this converter
 * deliberately does NOT cover (live chord transposition, section repeat).
 */
#include "sty.h"
#include "sty_ntt_tb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* SRA stage 1's "每小節開頭補值" switches - conceptually shared with
   stl.c's identically-named/valued copy of these same three macros: every bar of
   --sra 1 output gets a Bank Select(CC#0/CC#32)+Program Change refresh
   reflecting that channel's currently-tracked patch state (if
   SRA1_REFRESH_PATCH_PER_BAR), an unconditional Pitch Bend-center reset
   (if SRA1_RESET_PITCH_BEND_PER_BAR), and an unconditional Modulation-
   zero reset (if SRA1_RESET_MODULATION_PER_BAR) - unless a real event of
   that same kind already sits at that exact tick, in which case nothing
   is inserted (the real event already does the job). All three default
   to 1 (always fill); flip one to 0 to disable just that kind without
   touching the others. These three names/values must stay identical in
   both files - there is no shared header, so a future change to one
   must be mirrored in the other by hand. */
#define SRA1_REFRESH_PATCH_PER_BAR    1
#define SRA1_RESET_PITCH_BEND_PER_BAR 1
#define SRA1_RESET_MODULATION_PER_BAR 1

/* Switches, STL/STY common names/values - see stl.c's
   identical copy of these same two macros for the full rationale. The
   one STY-specific wrinkle: setup_state[]'s volume/pan fields (see
   sty_to_smf_sra1()) are initialized to the GM defaults below
   REGARDLESS of whether the Setup block itself ever sets CC7/CC10 -
   unlike program/bank_msb/bank_lsb's -1 "unknown" sentinel, there is no
   "unknown" state for these two fields, so every section's `entering`
   state (see sra1_compute_bar_cells()) always has a concrete value to
   fall back to. */
#define SRA1_REFRESH_VOLUME_PER_BAR 1
#define SRA1_REFRESH_PAN_PER_BAR    1

/* Switch, STL/STY common name/value - see stl.c's identical copy of
   this macro for the full rationale (GM default 127 "wide open", safe
   alongside CC11's common use for continuous swells/ramps since this
   only ever fills a bar head that has no real CC11 event of its own). */
#define SRA1_REFRESH_EXPRESSION_PER_BAR 1

/* Switch, STL/STY common
   name/value: whether every bar of --sra 1 output also gets a "GCV"
   (General Chord Voicing) marker - a Control Change on that bar's own
   output channel, controller MIDI_CC_SRA_GCV, value 0 = off / 127 = on
   (see sra1_push_gcv() for why it has to carry a channel)
   - unconditional,
   every bar, every channel that has content in that segment, never
   skipped (unlike SRA1_REFRESH_PATCH_PER_BAR etc. above, which skip a
   bar already covered by a real event - a source file has no GCV of its
   own to carry, so there is nothing to skip for).  Note this is a
   statement about the CONCEPT, not about the controller number: source
   data that happens to use the same CC number would still be
   indistinguishable on the wire, which is exactly why
   MIDI_CC_SRA_GCV moved off 102 (see its own comment).
   Defaults to 1 (always include). .STY has no native ACV-equivalent
   concept at all (that's an .STL-only, still-undecoded feature), unlike
   stl.c's own copy of this macro for the .STL side,
   where the state IS derived from file content (`t->acv_count > 0`).

   On .STY's side, by design requirement, the state is now derived from CASM's
   own Retrigger Rule (RTR) instead of a fixed channel number: on when
   this OUTPUT channel's current style part's CASM entry has RTR == 01H
   ("Pitch shift") or 02H ("Pitch shift to root") - the spec's own
   meaning for both, "how notes held through a chord change are
   handled", reused here as this project's own proxy for "this channel
   sounds PAD-like". Always checks range_mid specifically: a Ctb2 entry
   can have up to 3 independent RTR values - low/mid/high, see
   sty_casm_entry_t - and the mid range is the one used here. This
   REPLACES the previous "on for output
   channel 6 (Pad) only" rule entirely, not a separate mechanism
   alongside it - sty_emit_order_filled()'s own casm_src_for_output[]
   reverse-lookup (source channel -> output channel, the direction
   sty->casm[idx][] itself is indexed in) is what makes this per-bar,
   per-output-channel check possible. */
#define SRA1_INCLUDE_GCV_PER_BAR 1

/* Switch, conceptually
   shared with stl.c's identically-named copy of this same macro:
   whether a "manual channel" event - one whose CANONICAL channel
   (source channel looked up in CASM's own channel_remap, see
   copy_range()'s own comment for why this must NOT be checked on the
   raw source channel directly) is 0-7, the 8 channels a GM-style
   instrument reserves for the performer's own manual play, never one of
   the 8 accompaniment channels 8-15 this library actually converts (see
   sty_channel_default_name()'s own comment) - gets copied into the
   output .mid at all. Defaults to 0 (false): manual-channel events are
   DROPPED, not copied - this is what eliminates the channel collision
   between STY_SRA1_FINAL_CHANNEL's Chord 1/Chord 2/Pad destinations
   (4/5/6) and the real, non-empty manual-channel content that files
   carry on those exact same channel numbers. By design this only gates
   --sra 1/2
   (sty_to_smf_sra1()) now - copy_range() takes an explicit
   `convert_manual` PARAMETER rather than checking this macro directly
   (same shape as CONVERT_SUB_RHYTHM_EVENTS's own scoping below),
   sty_to_smf_sra1() passes this macro's own value, but
   sty_to_smf()/sty_to_smf_sra() (no --sra flag/--sra 0, sharing
   sty_to_smf_ordered()) always pass 1 unconditionally, ignoring this
   macro entirely - manual-channel events are always kept there,
   regardless of what this define is set to. .STL has no analogous
   concept (its format only ever stores the 8 named accompaniment parts
   - Bass/Ac1-6/Drums - never any extra "manual channel" data), so
   stl.c's copy of this macro has no code path to gate - it exists there
   only so the macro's name/value stays identical across both files,
   matching this project's existing convention for shared SRA1_*
   switches above. */
#define CONVERT_MANUAL_CHANNEL_EVENTS 0

/* Switch, sty2mid-ONLY - no stl.c
   counterpart, since .STL has no Sub Rhythm concept at all: whether
   "Sub Rhythm" (canonical channel 8, 0-based = channel 9 1-based -
   "Secondary percussion instruments" per the spec's own Table; checked
   on the CANONICAL channel, same reasoning as
   CONVERT_MANUAL_CHANNEL_EVENTS above) events get copied into --sra 1
   output. Defaults to 0 (false): dropped, not copied - plain GM synths
   have no special percussion-kit mapping on channel 9 (only channel 10
   is guaranteed one), so Sub Rhythm note data - almost certainly
   authored assuming a second drum-kit-mapped channel, same as the
   primary Rhythm channel (10) - plays back as ordinary pitched notes on
   whatever Program Change happens to be set, producing the "wrong"/
   odd-sounding result. Scoped to --sra 1 only (per
   explicit user request) via an explicit parameter threaded through
   copy_range()/sra1_compute_bar_cells(), NOT copy_range()'s own
   unconditional macro check the way CONVERT_MANUAL_CHANNEL_EVENTS
   works - sty_to_smf()/sty_to_smf_sra() (native/stage 0) keep Sub
   Rhythm content regardless of this macro's value. */
#define CONVERT_SUB_RHYTHM_EVENTS 0

/* Switch, sty2mid-ONLY - no stl.c counterpart (.STL has no
   notion of a per-section Set Tempo event at all, only the file-global
   Main/Fill/Ending split this macro doesn't touch). Whether in-style-part
   Set Tempo meta-events (0xFF 0x51) - the real ritardando/accelerando
   curves that Ending sections, and occasionally Intro sections, carry -
   get copied into --sra
   1/2 output. Defaults to 0 (false): not converted, matching every other
   stage's existing behavior (sty_to_smf()/sty_to_smf_sra() - native/stage
   0 - already never copy any Set Tempo event found inside a style part,
   only sty_build_header()'s single setup-block capture at tick 0; --sra
   1/2 previously inherited the same unconditional exclusion for free,
   since copy_range() drops SMF_META_SET_TEMPO unconditionally). Scoped to
   --sra 1/2 only via copy_range()'s own casm_row parameter (non-NULL only
   for sty_emit_order_filled()'s calls - see copy_range()'s own comment),
   NOT a blanket change to the exclusion list itself - so native/--sra 0
   keep today's behavior regardless of this macro's value. */
#define CONVERT_TEMPO_EVENTS 0

/* Switch, STL/STY common
   name/value: whether the output .mid gets exactly one whole blank bar
   of silence prepended at the very start, with every marker/note/Program
   Change/Control Change - everything sty_emit_order()/
   sty_emit_order_filled() produce - pushed back to start right after
   that one bar. Defaults to 1 (always pad). Deliberately NOT an attempt
   to detect or "fix" a pickup/anacrusis bar; this is simply an unconditional one-bar
   lead-in, independent of the source file's own content. By design
   explicit choice, Tempo/Time Signature stay at tick 0 (sty_build_header()
   is untouched) so the padded bar still plays at the correct tempo/time
   signature, and so does the Setup block's own channel initialization
   (Bank Select/Program Change/Pitch Bend - also untouched, for the same
   reason: the instruments should already be in the right state during
   the padded bar, not just after it) - only the real section content
   shifts.

   By design, this is --sra 0/1/2 ONLY
   (sty_to_smf_sra()/sty_to_smf_sra1(), both via sty_to_smf_ordered()'s
   own discard_setup_length parameter for --sra 0 - see its own comment)
   - sty_to_smf() (no --sra flag) never pads, regardless of this macro's
   value, and keeps sty_build_header()'s own setup_end_tick starting
   point untouched.

   For every caller this DOES apply to, it deliberately DISCARDS
   sty->setup_end_tick first (sty_build_header() itself always leaves
   *current_tick at setup_end_tick - see its own comment - so every
   such caller explicitly resets *current_tick to 0 before applying this
   macro): the lead-in is always exactly one bar, period, never "one bar
   PLUS whatever gap the Setup block's own marker happened to leave".
   A Setup block's real content sits at tick 0 with nothing scattered
   between there and setup_end_tick, so discarding that gap loses no
   real data: it is filler, an incidental side effect of setup_end_tick
   being a fixed 7680-tick authoring convention unrelated to any file's
   own bar length. For a file whose bar is not exactly 7680 ticks - a
   3/4 style, say - preserving that gap leaves the first real section
   NOT bar-aligned, landing mid-bar instead of on beat 1.
   Discarding setup_end_tick WITHOUT then padding has a second,
   independent failure mode: it makes the first real section's own
   replay_setup() call land at the exact same tick (0) as the Setup
   block's own real content, producing a redundant duplicate of every
   Program Change/Control Change the Setup block already pushed there. */
#define PAD_LEADING_BLANK_BAR 1

/* Switch, sty2mid-ONLY, in preparation
   for sty_filter_note()'s own future NTR/NTT step (currently a stub -
   see that function's own comment): whether a channel whose CASM NTR
   (Note Transposition Rule) is "Guitar" (Ctb2 value 02H/82H - Table 15
   byte 0) gets run through the Filter at all. Guitar NTR uses its own, structurally
   different NTT sub-table (All-Purpose/Stroke/Arpeggio - NOT the usual
   Melody/Chord/Bass/Melodic Minor/Harmonic Minor/Dorian vocabulary every
   other NTR value uses), so it is expected to need its own, separate
   transposition algorithm once step 2 of sty_filter_note()'s own TODOs
   is implemented - this switch exists so that algorithm's own
   introduction (whenever that happens) can be gated independently of
   everything else the Filter already does, the same way
   CONVERT_SUB_RHYTHM_EVENTS/CONVERT_MANUAL_CHANNEL_EVENTS above gate
   their own, unrelated categories. Defaults to 1 (true): a Guitar-NTR
   channel goes through the Filter like any other once that logic
   exists. Not yet read or referenced anywhere - sty_filter_note() has no
   NTR-dispatch of any kind yet to gate. */
#define CONVERT_GUITAR_TRACK 1

/* 1 = drop MegaVoice (Bank MSB 8) SFX/noise trigger notes (raw note >= 84)
   during --sra 1/2 conversion so GM/GS soundfonts do not play piercing
   high pitches (default); 0 = keep all notes verbatim. */
#ifndef STY_FILTER_MEGAVOICE_NOISE
#define STY_FILTER_MEGAVOICE_NOISE 1
#endif

#define MIDI_CC_BANK_SELECT_MSB 0u
#define MIDI_CC_MODULATION      1u
#define MIDI_CC_VOLUME          7u
#define MIDI_CC_PAN             10u
#define MIDI_CC_EXPRESSION      11u
#define MIDI_CC_BANK_SELECT_LSB 32u

/* GCV (General Chord Voicing) is carried as a Control Change rather than
   a meta event - see SRA1_INCLUDE_GCV_PER_BAR's own comment for why.
   102-119 is the MIDI 1.0 "undefined" controller block (GM/GS/XG assign
   nothing there), and 110-119 is reserved for this project's own use, so
   a future SRA-private flag can take the next number without a re-think.
   Value is a switch, written 0 = off / 127 = on, to be read back with
   the usual >= 64 threshold.
   110 rather than 102: some source files carry controller 102 of
   their own, which would be indistinguishable from the per-bar GCV
   marker on the wire.
   NOT shared with stl.c's identical define, by design - each converter
   keeps its own copy, like the MIDI_CC_* defines above. */
#define MIDI_CC_SRA_GCV         110u
#define MIDI_CC_SRA_GCV_OFF       0u
#define MIDI_CC_SRA_GCV_HOLD     64u
#define MIDI_CC_SRA_GCV_ON      127u

#define MIDI_CC_SRA_NTR         111u
#define MIDI_CC_SRA_NTR_TRANS     0u
#define MIDI_CC_SRA_NTR_FIXED    64u
#define MIDI_CC_SRA_NTR_GUITAR  127u

#define MIDI_CC_SRA_HIGHKEY     112u
#define MIDI_CC_SRA_HIGHKEY_DEFAULT 127u

static uint8_t sty_gcv_for_rtr(uint8_t rtr) {
    if (rtr == 1 || rtr == 2) return (uint8_t)MIDI_CC_SRA_GCV_HOLD;
    if (rtr == 3 || rtr == 4) return (uint8_t)MIDI_CC_SRA_GCV_ON;
    return (uint8_t)MIDI_CC_SRA_GCV_OFF;
}

/* ==================================================================== */
/* Small helpers                                                         */
/* ==================================================================== */

static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

const char *sty_strerror(sty_status_t code) {
    switch (code) {
        case STY_OK:         return "success";
        case STY_ERR_ARG:    return "invalid argument";
        case STY_ERR_MEMORY: return "memory allocation failure";
        case STY_ERR_IO:     return "file I/O error";
        case STY_ERR_FORMAT: return "input does not look like a recognized style file";
        default:             return "unknown error";
    }
}

/* Table 28: the valid style part marker strings, case-sensitive, in the
   fixed canonical order this library lays them out in (see sty.h). */
static const char *const STY_SECTION_NAMES[STY_SEC_COUNT] = {
    "Intro A", "Intro B", "Intro C", "Intro D",
    "Fill In AA", "Main A",
    "Fill In BB", "Main B",
    "Fill In CC", "Main C",
    "Fill In DD", "Main D",
    "Fill In AB", "Fill In BA",
    "Ending A", "Ending B", "Ending C", "Ending D"
};

const char *sty_section_name(sty_section_t sec) {
    if ((int)sec < 0 || sec >= STY_SEC_COUNT) return "?";
    return STY_SECTION_NAMES[sec];
}

/* Returns the matching sty_section_t for a marker's exact text, or -1 if
   it isn't one of the recognized style part names (e.g. "SFF1"/"SFF2"/
   "SInt", or anything else). text need not be NUL-terminated. */
static int match_section_name(const char *text, uint32_t len) {
    int i;
    for (i = 0; i < STY_SEC_COUNT; i++) {
        size_t nlen = strlen(STY_SECTION_NAMES[i]);
        if (nlen == len && memcmp(text, STY_SECTION_NAMES[i], len) == 0) return i;
    }
    return -1;
}

/* Table 32: fixed default accompaniment part per channel (0-based channel
   0-15, i.e. MIDI channel 1-16; only 8-15 / channels 9-16 are used). */
const char *sty_channel_default_name(int channel) {
    switch (channel) {
        case 8:  return "Sub Rhythm";
        case 9:  return "Rhythm";
        case 10: return "Bass";
        case 11: return "Chord 1";
        case 12: return "Chord 2";
        case 13: return "Pad";
        case 14: return "Phrase 1";
        case 15: return "Phrase 2";
        default: return "";
    }
}

/* ==================================================================== */
/* CASM parsing (Table 7-12): only the per-channel 8-char Name field is   */
/* read - see the scope decision in sty.h. Walked by recognizing the      */
/* 4-character structure IDs directly (Sdec/Ctab/Ctb2/Cntt), the          */
/* alternative method the spec itself suggests, rather than computing     */
/* exact structure counts from declared sizes.                            */
/* ==================================================================== */

/* Splits Sdec's comma-separated style-part-name text (Table 9, e.g.
   "Main A,Main B,Fill In AA") into matched sty_section_t indices, marking
   sec_mask[idx] = 1 for each. Unrecognized names (there shouldn't be any
   in a well-formed file) are silently ignored. */
static void mark_sdec_sections(const uint8_t *text, uint32_t len, int sec_mask[STY_SEC_COUNT]) {
    uint32_t start = 0, i;
    for (i = 0; i <= len; i++) {
        if (i == len || text[i] == ',') {
            int idx = match_section_name((const char *)text + start, i - start);
            if (idx >= 0) sec_mask[idx] = 1;
            start = i + 1;
        }
    }
}

/* Fills one sty_ntt_range_t from 6 consecutive bytes (Table 12 bytes
   20-25 for a "Ctab" structure, or one of Table 15's 3 "Ctb2" sub-
   structures) - same byte order (NTR, NTT, HighKey, NoteLow, NoteHigh,
   RTR) in every case per the spec. */
static void read_ntt_range(const uint8_t *b, sty_ntt_range_t *r) {
    r->ntr = b[0];
    r->ntt = b[1];
    r->high_key = b[2];
    r->note_low_limit = b[3];
    r->note_high_limit = b[4];
    r->rtr = b[5];
}

static void parse_cseg(const uint8_t *data, uint32_t len, sty_file_t *out) {
    uint32_t pos = 0;
    int sec_mask[STY_SEC_COUNT];
    int have_sdec = 0;

    memset(sec_mask, 0, sizeof(sec_mask));

    while (pos + 8 <= len) {
        const uint8_t *id = data + pos;
        uint32_t inner_len = rd_be32(data + pos + 4);
        const uint8_t *inner = data + pos + 8;
        if (pos + 8 + (uint64_t)inner_len > len) break; /* corrupt/truncated */

        if (memcmp(id, "Sdec", 4) == 0) {
            mark_sdec_sections(inner, inner_len, sec_mask);
            have_sdec = 1;
        } else if ((memcmp(id, "Ctab", 4) == 0 || memcmp(id, "Ctb2", 4) == 0) && inner_len >= 10) {
            int is_ctb2 = memcmp(id, "Ctb2", 4) == 0;
            int src = inner[0] & 0x0F;
            int dest = inner[9] & 0x0F;
            sty_channel_label_t *lbl = &out->channel_label[dest];
            int i;

            if (have_sdec) {
                for (i = 0; i < STY_SEC_COUNT; i++)
                    if (sec_mask[i]) out->channel_remap[i][src] = (uint8_t)dest;
            }

            for (i = 0; i < 8; i++) lbl->name[i] = (char)inner[1 + i];
            lbl->name[8] = '\0';
            while (i > 0 && lbl->name[i - 1] == ' ') { lbl->name[--i] = '\0'; }

            /* Source Root/Chord Type/Chord Mute (Table 12 bytes 13-19)
               are laid out identically in Ctab and Ctb2 - common to
               both, read unconditionally once inner_len covers them. */
            if (have_sdec && inner_len >= 20) {
                sty_casm_entry_t entry;
                memset(&entry, 0, sizeof(entry));
                entry.present = 1;
                entry.is_ctb2 = is_ctb2;
                memcpy(entry.chord_mute, inner + 13, 5);
                entry.source_root = inner[18];
                entry.source_chord_type = inner[19];

                if (is_ctb2 && inner_len >= 40) {
                    /* Table 13/15: up to 3 note-range sub-structures
                       (low/mid/high), each its own NTR/NTT/HighKey/
                       NoteLow/NoteHigh/RTR - see sty_ntt_range_t. */
                    entry.mid_low_note = inner[20];
                    entry.mid_high_note = inner[21];
                    read_ntt_range(inner + 22, &entry.range_low);
                    read_ntt_range(inner + 28, &entry.range_mid);
                    read_ntt_range(inner + 34, &entry.range_high);
                } else if (!is_ctb2 && inner_len >= 26) {
                    /* Table 12: a single NTR/NTT/HighKey/NoteLow/
                       NoteHigh/RTR set (no low/mid/high split) - spec-
                       only, untested (see sty.h's file header
                       comment: real files use "Ctb2"). Stored into
                       range_mid only; mid_low_note/mid_high_note are
                       left at their "whole keyboard, no split" defaults
                       (0 / 0, matching Ctb2's own "unused" sentinel for
                       the low side - Ctab has no equivalent sentinel to
                       copy for the high side, so this is this library's
                       own convention, not the spec's). */
                    read_ntt_range(inner + 20, &entry.range_mid);
                }

                for (i = 0; i < STY_SEC_COUNT; i++)
                    if (sec_mask[i]) out->casm[i][src] = entry;
            }
        }
        /* "Cntt" (an override table for the transposition rule) is
           intentionally not decoded - not needed for the "no live
           transposition" scope. */

        pos += 8 + inner_len;
    }
}

static void parse_casm(const uint8_t *data, uint32_t len, sty_file_t *out) {
    uint32_t pos = 0;
    while (pos + 8 <= len) {
        const uint8_t *id = data + pos;
        uint32_t inner_len = rd_be32(data + pos + 4);
        const uint8_t *inner = data + pos + 8;
        if (pos + 8 + (uint64_t)inner_len > len) break;

        if (memcmp(id, "CSEG", 4) == 0) {
            parse_cseg(inner, inner_len, out);
        }
        pos += 8 + inner_len;
    }
}

/* Scans the file's top-level chunks (same generic shape smf.c's alien-
   chunk skipping uses) purely to locate the CASM chunk, if any - the
   already-loaded smf_t doesn't retain byte offsets, so this is a small,
   independent re-walk rather than a modification to smf.c. */
static void find_and_parse_casm(const uint8_t *buf, size_t len, sty_file_t *out) {
    size_t pos;
    uint32_t hdr_len;

    if (len < 14 || memcmp(buf, "MThd", 4) != 0) return;
    hdr_len = rd_be32(buf + 4);
    pos = 8 + hdr_len;

    while (pos + 8 <= len) {
        const uint8_t *id = buf + pos;
        uint32_t chunk_len = rd_be32(buf + pos + 4);
        size_t data_start = pos + 8;
        if (data_start + (uint64_t)chunk_len > len) break;

        if (memcmp(id, "CASM", 4) == 0) {
            parse_casm(buf + data_start, chunk_len, out);
        }
        pos = data_start + chunk_len;
    }
}

/* ==================================================================== */
/* Loading                                                               */
/* ==================================================================== */

static void scan_midi_section(const smf_track_t *t, sty_file_t *out) {
    uint32_t abs_tick = 0;
    int current_open = -1;
    int setup_captured = 0;
    uint32_t i;

    for (i = 0; i < t->count; i++) {
        const smf_event_t *e = &t->events[i];
        abs_tick += e->delta_time;

        if (e->kind != SMF_EVENT_META) continue;

        if (e->meta_type == SMF_META_TRACK_NAME && out->style_name[0] == '\0') {
            uint32_t cap = (uint32_t)sizeof(out->style_name) - 1;
            uint32_t n = e->ext_len < cap ? e->ext_len : cap;
            memcpy(out->style_name, e->ext_data ? (const char *)e->ext_data : "", n);
            out->style_name[n] = '\0';
        } else if (e->meta_type == SMF_META_SET_TEMPO && !setup_captured && e->ext_len == 3) {
            memcpy(out->tempo_data, e->ext_data, 3);
            out->has_tempo = 1;
        } else if (e->meta_type == SMF_META_TIME_SIGNATURE && !setup_captured && e->ext_len == 4) {
            memcpy(out->timesig_data, e->ext_data, 4);
            out->has_timesig = 1;
        } else if (e->meta_type == SMF_META_MARKER) {
            const char *text = e->ext_data ? (const char *)e->ext_data : "";
            uint32_t len = e->ext_len;

            if (current_open >= 0) {
                out->sections[current_open].end_tick = abs_tick;
                current_open = -1;
            }

            if (len == 4 && memcmp(text, "SFF1", 4) == 0) {
                out->is_sff2 = 0;
            } else if (len == 4 && memcmp(text, "SFF2", 4) == 0) {
                out->is_sff2 = 1;
            } else {
                int idx = match_section_name(text, len);
                if (idx >= 0) {
                    out->sections[idx].present = 1;
                    out->sections[idx].start_tick = abs_tick;
                    current_open = idx;
                    if (!setup_captured) {
                        out->setup_end_tick = abs_tick;
                        setup_captured = 1;
                    }
                }
            }
        }
    }

    if (current_open >= 0) out->sections[current_open].end_tick = abs_tick;
    if (!setup_captured) out->setup_end_tick = abs_tick; /* no recognized section at all */
}

sty_file_t *sty_load_memory(const uint8_t *buf, size_t len, sty_status_t *out_status) {
    sty_status_t status = STY_OK;
    sty_file_t *sty = NULL;
    smf_status_t smf_st;
    int ch;

    if (!buf || len == 0) { status = STY_ERR_ARG; goto done; }

    sty = calloc(1, sizeof(*sty));
    if (!sty) { status = STY_ERR_MEMORY; goto done; }

    sty->midi = smf_load_memory(buf, len, &smf_st);
    if (!sty->midi) { status = STY_ERR_FORMAT; goto done; }
    if (sty->midi->ntrks == 0) { status = STY_ERR_FORMAT; goto done; }

    scan_midi_section(sty->midi->tracks[0], sty);

    for (ch = 0; ch < 16; ch++) {
        int s;
        sty->channel_label[ch].name[0] = '\0';
        for (s = 0; s < STY_SEC_COUNT; s++) sty->channel_remap[s][ch] = (uint8_t)ch;
    }
    find_and_parse_casm(buf, len, sty);

done:
    if (status != STY_OK && sty) { sty_free(sty); sty = NULL; }
    if (out_status) *out_status = status;
    return sty;
}

sty_file_t *sty_load_file(const char *path, sty_status_t *out_status) {
    FILE *f;
    uint8_t *buf = NULL;
    long size;
    sty_file_t *sty = NULL;
    sty_status_t status = STY_OK;

    if (!path) { status = STY_ERR_ARG; goto done; }

    f = fopen(path, "rb");
    if (!f) { status = STY_ERR_IO; goto done; }

    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); status = STY_ERR_IO; goto done; }
    size = ftell(f);
    if (size < 0) { fclose(f); status = STY_ERR_IO; goto done; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); status = STY_ERR_IO; goto done; }

    buf = malloc((size_t)size);
    if (!buf) { fclose(f); status = STY_ERR_MEMORY; goto done; }

    if (size > 0 && fread(buf, 1, (size_t)size, f) != (size_t)size) {
        fclose(f); free(buf); status = STY_ERR_IO; goto done;
    }
    fclose(f);

    sty = sty_load_memory(buf, (size_t)size, &status);
    free(buf);

done:
    if (out_status) *out_status = status;
    return sty;
}

void sty_free(sty_file_t *sty) {
    if (!sty) return;
    smf_free(sty->midi);
    free(sty);
}

/* ==================================================================== */
/* Conversion to smf_t                                                   */
/* ==================================================================== */

/* Every event pushed here is a MIDI channel-voice event
   (status/data1/data2/data_len), written via smf_track_add_midi().
   There used to be a parallel meta-event shape (is_meta/meta_type/
   meta_data/meta_len, written via smf_track_add_meta(), mirroring
   stl.c's raw_event_t); GCV was its only user and became a Control
   Change, so the whole meta path was removed.  The meta
   events this converter still emits - track name, markers, tempo, time
   signature - are added to the track directly, not through here. */
typedef struct {
    uint32_t tick;
    uint8_t status;
    uint8_t data1;
    uint8_t data2;
    uint8_t data_len;
} out_evt_t;

typedef struct {
    out_evt_t *events;
    uint32_t count;
    uint32_t cap;
} chan_events_t;

/* IMPORTANT, rule: when Bank Select (CC#0/CC#32) + Program Change share a tick
   with a Note On in the final output, they must come before it - the
   instrument must be set before the note sounds. This function has NO
   sort step - events land in the output in exactly the order they were
   pushed, and sty_finish_tracks() writes chans[ch].events out in that
   same order unchanged. Today this holds only because (1) replay_setup()
   is always called before copy_range() for the same section (so its
   events land first by call order, not by an explicit sort), and (2) the
   source files' own recorded Bank Select/Program Change already comes
   before same-tick notes. Ordinary CC does NOT carry that guarantee.
   Any future change that reorders, inserts, or duplicates events here
   (a new --sra stage, a new channel remap, a new fill mechanism, etc.)
   must not break this ordering. If a future case can't rely on call
   order or source-file order alone, add an explicit tiebreak sort here,
   the same way stl.c's raw_event_cmp()/qsort() already does. */
static int chan_push(chan_events_t *c, uint32_t tick, uint8_t status,
                      uint8_t data1, uint8_t data2, uint8_t data_len) {
    if (c->count == c->cap) {
        uint32_t newcap = c->cap ? c->cap * 2 : 16;
        out_evt_t *np = realloc(c->events, (size_t)newcap * sizeof(out_evt_t));
        if (!np) return -1;
        c->events = np;
        c->cap = newcap;
    }
    c->events[c->count].tick = tick;
    c->events[c->count].status = status;
    c->events[c->count].data1 = data1;
    c->events[c->count].data2 = data2;
    c->events[c->count].data_len = data_len;
    c->count++;
    return 0;
}

/* ==================================================================== */
/* STY Filter (--sra 1 only) - architecture skeleton, not yet functional */
/* ==================================================================== */

/* Which of .STL's own x3-chord labels this call is generating - mirrors
   CHORD_LABELS' own order in sty_to_smf_sra1() (" (Major)"/" (minor)"/
   " (7th)"), NOT CASM's full Source Chord Type vocabulary (Table 12 byte
   19, 0x00-0x22): this is deliberately narrowed to the 3 values .STY's
   --sra output needs to line up with .STL's, same scope narrowing
   sty_to_smf_sra1()'s own CHORD_LABELS already makes. */
typedef enum {
    STY_FILTER_CHORD_MAJOR = 0,
    STY_FILTER_CHORD_MINOR = 1,
    STY_FILTER_CHORD_7TH   = 2
} sty_filter_chord_t;

/* Outcome of running one source note through the Filter for one target
   chord. */
typedef struct {
    int play;       /* 0 = Chord Mute says this chord type is muted on this
                        channel - drop the note entirely (no Note On, no
                        Note Off); meaningful independent of the fields
                        below, which are unused when this is 0 */
    uint8_t note;   /* the note to actually play - transposed (NTR/NTT)
                        and range-clamped (Note Low/High Limit) - equals
                        the input note unchanged until those two steps
                        are implemented (see this function's own TODOs) */
} sty_filter_result_t;

/* Table 12/15 "Source/target chord type" code for one of the 3 values
   this library's x3-chord convention needs - same 0x00-0x21 vocabulary
   CASM's own Source Chord Type field uses (Table 12). */
static uint8_t sty_filter_target_chord_code(sty_filter_chord_t target) {
    switch (target) {
        case STY_FILTER_CHORD_MAJOR: return 0x00; /* Maj */
        case STY_FILTER_CHORD_MINOR: return 0x08; /* min */
        case STY_FILTER_CHORD_7TH:   return 0x13; /* 7th */
        default:                     return 0x00;
    }
}

/* Chord Mute bit for one of the 3 target chords above (Table 12 bytes
   13-17 / sty_casm_entry_t.chord_mute - chapter 5.2.3/5.2.4): 1 = play
   the accompaniment when this chord is held, 0 = muted. Bit positions
   read directly off the spec's own Chord Mute Part tables: Maj is Part
   5 (chord_mute[4]) bit 0; min is Part 4 (chord_mute[3]) bit 0; 7th is
   Part 3 (chord_mute[2]) bit 3. */
static int sty_filter_chord_audible(const sty_casm_entry_t *casm, sty_filter_chord_t target) {
    switch (target) {
        case STY_FILTER_CHORD_MAJOR: return (casm->chord_mute[4] & 0x01) != 0;
        case STY_FILTER_CHORD_MINOR: return (casm->chord_mute[3] & 0x01) != 0;
        case STY_FILTER_CHORD_7TH:   return (casm->chord_mute[2] & 0x08) != 0;
        default:                     return 1;
    }
}

/* Which of a Ctb2 entry's up to 3 note-range sub-structures (Table 13/
   15) governs `note` - mid_low_note == 0 means "no separate low range"
   and mid_high_note == 0x7F means "no separate high range" (the spec's
   own sentinels), both already preserved verbatim by parse_cseg(). A
   non-Ctb2 (Ctab) entry has no split at all - everything lives in
   range_mid (see sty_casm_entry_t's own comment). */
static const sty_ntt_range_t *sty_filter_pick_range(const sty_casm_entry_t *casm, uint8_t note) {
    if (!casm->is_ctb2) return &casm->range_mid;
    if (casm->mid_low_note != 0 && note < casm->mid_low_note) return &casm->range_low;
    if (casm->mid_high_note != 0x7F && note > casm->mid_high_note) return &casm->range_high;
    return &casm->range_mid;
}

/* One semitone-offset lookup into sty_ntt_tb.h's 6 tables, selected by
   NTT value, using the NEWER Ctb2 NTT numbering (Table 15), NOT the
   older Ctab byte-21 table's different numbering. The two numberings
   genuinely differ; real files use Ctb2, so its numbering is the one
   that matters here. Bit 7 of the raw ntt byte is a separate
   "Bass on/off" flag (Table 15 byte 1's own note), not part of the
   table selector, so it's masked off first.

   sty_ntt_tb.h only ships 6 of the spec's 11 named NTT values (Melody/
   Chord/MelodicMinor/HarmonicMinor/NaturalMinor, plus Bypass) - a "5th
   Variation" value (04H/06H/08H) reuses its own base table unchanged
   (no dedicated "5th Var" table exists to reuse instead), and Dorian/
   Dorian 5th Var (09H/0AH, no table at all provided) fall back to
   Bypass (rel_tgt == rel_src, i.e. this function's own caller sees no
   chord-quality adjustment for those two values) - both simplifications
   are this library's own choice in the absence of dedicated tables, not
   something the spec itself states, and should be revisited if a
   concrete case needing the real distinction ever turns up. */
static uint8_t sty_filter_ntt_lookup(uint8_t ntt_raw, uint8_t src_chord, uint8_t tgt_chord, uint8_t rel_src) {
    uint8_t ntt = (uint8_t)(ntt_raw & 0x7F);
    if (src_chord >= 34 || tgt_chord >= 34) return rel_src;
    switch (ntt) {
        case 0x01: return NTT_MELODY_TABLE[src_chord][tgt_chord][rel_src];
        case 0x02: return NTT_CHORD_TABLE[src_chord][tgt_chord][rel_src];
        case 0x03: case 0x04: return NTT_MELODIC_MIN_TABLE[src_chord][tgt_chord][rel_src];
        case 0x05: case 0x06: return NTT_HARMONIC_MIN_TABLE[src_chord][tgt_chord][rel_src];
        case 0x07: case 0x08: return NTT_NATURAL_MIN_TABLE[src_chord][tgt_chord][rel_src];
        case 0x00: case 0x09: case 0x0A: default: return rel_src; /* Bypass, or Dorian (no table) */
    }
}

#define STY_FILTER_GUITAR_IGNORE 0xFFu

/* NTR == "Guitar" (02H) lookup table - ported from doc/ProcGuitar.c's own
   GUITAR_LUT (fixing that reference file's own array-dimension typo:
   `uint8_t GUITAR_LUT[CHORD_COUNT]` initialized with 12-wide rows can't
   actually compile as written; the clear intent, preserved here, is
   `[3][12]`). Source notes are read as 6 fixed "string trigger" pitch
   classes (0/1/2/4/5/7/9/11 - see the comment on each row below), each
   mapped to one fixed absolute MIDI note per target chord, reproducing a
   single fixed open-chord guitar voicing (e.g. Major's own row is the
   classic "x-3-2-0-1-0" C-major open-chord shape) - pitch classes
   3/6/8/10 are never valid string triggers (STY_FILTER_GUITAR_IGNORE).
   Indexed by sty_filter_chord_t directly (Major=0/minor=1/7th=2 matches
   doc/ProcGuitar.c's own ChordType enum order exactly). */
static const uint8_t STY_FILTER_GUITAR_LUT[3][12] = {
    /* Major: x-3-2-0-1-0 */
    { 48, 55, STY_FILTER_GUITAR_IGNORE, STY_FILTER_GUITAR_IGNORE, 48, 52,
      STY_FILTER_GUITAR_IGNORE, 55, STY_FILTER_GUITAR_IGNORE, 60, STY_FILTER_GUITAR_IGNORE, 64 },
    /* minor: x-3-5-5-4-3 */
    { 48, 55, STY_FILTER_GUITAR_IGNORE, STY_FILTER_GUITAR_IGNORE, 48, 55,
      STY_FILTER_GUITAR_IGNORE, 60, STY_FILTER_GUITAR_IGNORE, 63, STY_FILTER_GUITAR_IGNORE, 67 },
    /* 7th: x-3-2-3-1-0 */
    { 48, 55, STY_FILTER_GUITAR_IGNORE, STY_FILTER_GUITAR_IGNORE, 48, 52,
      STY_FILTER_GUITAR_IGNORE, 58, STY_FILTER_GUITAR_IGNORE, 60, STY_FILTER_GUITAR_IGNORE, 64 }
};

/* doc/ProcGuitar.c's own decode_guitar_note(): source notes outside
   [36,71] are filtered as noise (IGNORE); everything else is a direct
   1-to-1 lookup, by target chord and source pitch class, into the fixed
   voicing table above - no root-shift of any kind is applied (per the
   reference algorithm as given - see sty_filter_note()'s own comment on
   this), so this returns the SAME absolute notes regardless of
   casm->source_root. */
static uint8_t sty_filter_guitar_note(uint8_t source_note, sty_filter_chord_t target) {
    if (source_note < 36 || source_note > 71) return STY_FILTER_GUITAR_IGNORE;

    /* Reserved sub-zone hooks within the valid [36,71] range, for future
       per-register processing (e.g. velocity) - not yet implemented,
       placeholder only; the note-mapping result below is unaffected. */
    if (source_note <= 47) {
        /* Sub-zone 2A: C2 ~ B2 (MIDI 36..47) - Muted / Palm Mute Guitar */

    } else if (source_note <= 59) {
        /* Sub-zone 2B: C3 ~ B3 (MIDI 48..59) - Standard Open String / Strum */

    } else {
        /* Sub-zone 2C: C4 ~ B4 (MIDI 60..71) - Higher Fret Position / Harmonics */

    }

    return STY_FILTER_GUITAR_LUT[target][source_note % 12];
}

/* THE STY FILTER. Every Note On/Note Off event copy_range() (below)
   copies while generating a --sra 1 x3-chord group passes through here
   first - once independently for the On and once for the matching Off,
   deliberately not sharing any state between the two calls: both are a
   pure function of the same (casm, target, source_note) inputs, so they
   always agree on whether to play the note and what to transpose it to,
   without needing to track "which notes did I just mute" across the
   call. `casm` is the resolved (style-part-group, source-channel) CASM
   entry (sty_file_t.casm[idx][ch], see sty.h) - NULL (or ->present == 0)
   means CASM has nothing to say about this channel for this style part,
   so the note passes through completely unmodified.

   Implements the 5-step design - ported from doc/ProcNTT_C.c's own reference
   transpose_from_c_root() algorithm, using sty_ntt_tb.h's 6 tables.
   SRA's x3-chord convention requires every converted template (Major/
   minor/7th) to be rooted at C (target_root = 0), so any style
   authored in a non-C source_root is transposed to C here as well.

   STEP 4 (Guitar NTR) is implemented via sty_filter_guitar_note() - see
   its own comment for the fixed-voicing lookup ported from
   doc/ProcGuitar.c - gated by CONVERT_GUITAR_TRACK the same way as any
   other Guitar-NTR note (STEP 1 above already muted it entirely when
   that switch is off, so this is only reached when it's on).

   STEP 5 (RTR == Pitch Shift/Pitch shift to root -> insert a GCV On/Off
   at the start of every bar) is NOT implemented in this function - it
   doesn't fit this function's per-note signature (it's a per-bar, per-
   channel decision, not a per-note one) - it has its own, separate hook
   in sty_emit_order_filled() instead, alongside the existing
   SRA1_INCLUDE_GCV_PER_BAR/sra1_push_gcv() per-bar mechanism. */
static sty_filter_result_t sty_filter_note(const sty_casm_entry_t *casm,
                                            sty_filter_chord_t target,
                                            uint8_t source_note,
                                            int mute_if_no_casm) {
    sty_filter_result_t out;
    out.play = 1;
    out.note = source_note;
    if (!casm || !casm->present) {
        if (mute_if_no_casm) out.play = 0;
        return out;
    }

    /* STEP 1: decide whether to play at all. */
    {
        const sty_ntt_range_t *rg = sty_filter_pick_range(casm, source_note);
        if (!CONVERT_GUITAR_TRACK && rg->ntr == 2) { out.play = 0; return out; }
        if (!sty_filter_chord_audible(casm, target)) { out.play = 0; return out; }
    }

    {
        const sty_ntt_range_t *rg = sty_filter_pick_range(casm, source_note);
        uint8_t tgt_chord = sty_filter_target_chord_code(target);
        int note = (int)source_note;

        /* STEP 4: Guitar - doc/ProcGuitar.c's own fixed-voicing lookup
           (see sty_filter_guitar_note()'s own comment); its own IGNORE
           sentinel means this specific note is filtered out (not part
           of the fixed voicing for this chord), same effect as STEP 1's
           Chord Mute but decided per-note instead of per-channel. */
        if (rg->ntr == 2) {
            uint8_t gnote = sty_filter_guitar_note(source_note, target);
            if (gnote == STY_FILTER_GUITAR_IGNORE) { out.play = 0; return out; }
            out.note = gnote;
            return out;
        }

        /* STEP 2: Root Trans pre-normalization (subtract Source Root;
           +12 once if that dips below this range's own Note Low Limit -
           guards the %12 lookup below against a negative intermediate).
           NTR == 1 (Root Fixed): explicitly no change here, per the
           step 2b. */
        if (rg->ntr == 0) {
            note = (int)source_note - (int)casm->source_root;
            if (note < (int)rg->note_low_limit) note += 12;
        }

        /* STEP 3: chord-table lookup, only for Root Fixed/Root Trans
           (STEP 1's Guitar case already returned above). */
        if (rg->ntr == 0 || rg->ntr == 1) {
            uint8_t ntt_masked = (uint8_t)(rg->ntt & 0x7F);
            /* doc/ProcNTT_C.c's own early exit: Root Fixed + Bypass
               leaves the note completely untouched (no root
               reassociation at all, unlike Root Trans's own bypass
               case, which still applies root_shift below). */
            if (rg->ntr == 1 && ntt_masked == 0) return out;

            {
                /* For NTR == 0 (Root Trans), STEP 2 already subtracted source_root,
                   so `note` is already C-rooted; for NTR == 1 (Root Fixed), compute
                   the interval relative to source_root before looking up NTT, then
                   shift to target_root = 0 (C). */
                uint8_t rel_src = (rg->ntr == 0)
                    ? (uint8_t)(((note % 12) + 12) % 12)
                    : (uint8_t)((((note - (int)casm->source_root) % 12) + 12) % 12);
                uint8_t rel_tgt = sty_filter_ntt_lookup(rg->ntt, casm->source_chord_type, tgt_chord, rel_src);
                if (rg->ntr == 0) {
                    int ntt_diff = (int)rel_tgt - (int)rel_src;
                    if (ntt_diff > 6) ntt_diff -= 12;
                    if (ntt_diff < -6) ntt_diff += 12;
                    note = note + ntt_diff;
                } else { /* ntr == 1, Root Fixed -> target_root = 0 (C) */
                    int src_pc = ((note % 12) + 12) % 12;
                    int fixed_diff = (int)rel_tgt - src_pc;
                    if (fixed_diff > 6) fixed_diff -= 12;
                    if (fixed_diff < -6) fixed_diff += 12;
                    note = note + fixed_diff;
                }
            }
        }

        /* Note Low/High Limit octave-folding (doc/ProcNTT_C.c's own
           step 5), then clamp into the legal MIDI range. */
        if (rg->note_low_limit <= rg->note_high_limit) {
            while (note < (int)rg->note_low_limit && (note + 12) <= (int)rg->note_high_limit) note += 12;
            while (note > (int)rg->note_high_limit && (note - 12) >= (int)rg->note_low_limit) note -= 12;
        }
        if (note < 0) note = 0;
        if (note > 127) note = 127;
        out.note = (uint8_t)note;
    }
    return out;
}

/* Copies every event in the source track whose absolute tick falls in
   [range_start, range_end) into the per-channel buckets (MIDI channel
   events) or the meta track (sysex/copyright/text - anything else that
   isn't a marker/track-name/time-signature, which are handled
   separately by the caller, plus Set Tempo - normally also excluded,
   unless casm_row is non-NULL and CONVERT_TEMPO_EVENTS is true, see
   that macro's own comment), repositioning each to
   out_base + (source_tick - range_start).

   A MIDI event is dropped entirely, unless `convert_manual` is set (the
   caller decides this - see its own comment: CONVERT_MANUAL_CHANNEL_EVENTS
   only ever gates --sra 1's own calls now, by design
   requirement; every native/stage 0 caller passes 1 unconditionally,
   ignoring the macro - see sty_emit_order()'s own call site), when its
   CANONICAL channel - its own
   source channel looked up in canonical_remap, the per-style-part
   channel-to-accompaniment-part table CASM's Ctab/Ctb2 describes
   (sty->channel_remap[idx], BEFORE any further STY_SRA1_FINAL_CHANNEL
   composition - see sty_emit_order_filled()'s own comment for why this
   must be kept separate from `remap`, which IS composed) - is one of
   the 8 "manual" channels (0-7). This is NOT the same as checking the
   event's raw source channel directly (an earlier version of this
   function did that: real files commonly have accompaniment content
   whose SOURCE channel sits in the 0-7 range yet whose CASM remap
   entry explicitly retargets it to a real accompaniment destination
   (8-15), so checking the raw source channel there silently drops the
   bulk of a real instrument's content).  canonical_remap may be NULL
   (treated as identity - see this function's callers for when that's
   correct).

   drop_sub_rhythm, if non-zero, additionally drops an event whose
   CANONICAL channel is 8 (Sub Rhythm) regardless of
   CONVERT_SUB_RHYTHM_EVENTS's own value - the caller decides whether
   that macro applies here at all (see its own comment: --sra 1 only,
   never native/stage 0), this function just does what it's told.

   casm_row, if non-NULL, is this style-part-group's own sty_file_t.casm
   row (sty->casm[idx], indexed by SOURCE channel 0-15, same indexing as
   remap/canonical_remap above) - every Note On/Note Off event then runs
   through sty_filter_note() (see its own comment) for target_chord
   before being pushed; casm_row == NULL (every native/stage 0 caller,
   and sty_build_header()'s own Setup-block call, which isn't a style
   part to begin with) skips the Filter entirely, identical to today's
   behavior. target_chord is unused when casm_row is NULL.

   note_open/close_at_end implement the same "no stuck notes, no
   overflow past this call's own range" guarantee stl.c's
   emit_one_segment()/emit_part_bars_sra1_realbar() already have -
   adapted to this function's own event-STREAMING shape (stl.c instead
   walks a pre-parsed onset+gate note list, so it can clip/drop by
   simple arithmetic; this function sees raw interleaved On/Off events,
   so it must track which (output channel, output note) pairs are
   currently sounding instead). note_open[ch][note] is 1 while that note
   is on; a Note On sets it, a Note Off (or a Note On with velocity 0,
   the standard running-status convention) clears it. The range check
   above (`abs_tick >= range_end: break`) already guarantees a Note On's
   own onset is always < range_end for anything this function pushes -
   stl.c's separate "onset past the boundary: drop entirely" rule has no
   extra work to do here, it falls out of that same check for free. What
   it does NOT guarantee is that a note's matching Off also lands before
   range_end; close_at_end, if true, closes that gap: after the event
   loop, any (channel, note) still marked open gets a synthetic Note Off
   pushed at this call's own end tick (out_base + (range_end -
   range_start)), then is cleared. close_at_end must be false for a
   call whose range is an artificial mid-segment chunk (sty_emit_order_
   filled()'s own per-bar splitting, done only to interleave each bar's
   CC/PC/GCV refresh - see that function's own comment on this) where a
   note legitimately sustaining from one bar into the next must NOT be
   cut - note_open is instead carried across those calls by the caller
   (same array, passed again) and only closed on the call that reaches a
   genuine segment/repeat boundary. Both must be non-NULL together, or
   both NULL (no tracking/closing at all - not used by any caller today,
   kept only so a future caller that doesn't need the guarantee isn't
   forced to carry a throwaway array).
   Returns 0 on success. */
static int copy_range(const smf_track_t *src, uint32_t range_start, uint32_t range_end,
                       uint32_t out_base, const uint8_t *remap, const uint8_t *canonical_remap,
                       int convert_manual, int drop_sub_rhythm, chan_events_t chans[16],
                       smf_track_t *meta_track, uint32_t *meta_prev_tick,
                       const sty_casm_entry_t *casm_row, sty_filter_chord_t target_chord,
                       int mute_missing_casm,
                       unsigned char note_open[][128], int close_at_end,
                       uint16_t megavoice_mask) {
    uint32_t abs_tick = 0;
    uint32_t i;
    uint16_t mv_mask = megavoice_mask;

    for (i = 0; i < src->count; i++) {
        const smf_event_t *e = &src->events[i];
        abs_tick += e->delta_time;
        if (abs_tick < range_start) continue;
        if (abs_tick >= range_end) break; /* events are tick-ordered; nothing more can match */

        {
            uint32_t out_tick = out_base + (abs_tick - range_start);

            if (e->kind == SMF_EVENT_MIDI) {
                int ch = e->status & 0x0F;
                int out_ch = remap ? (remap[ch] & 0x0F) : ch;
                int canon = canonical_remap ? (canonical_remap[ch] & 0x0F) : ch;
                uint8_t new_status = (uint8_t)((e->status & 0xF0) | out_ch);
                uint8_t hi = (uint8_t)(e->status & 0xF0);
                uint8_t out_data0 = e->data[0];
                if (!convert_manual && canon < 8) continue;
                if (drop_sub_rhythm && canon == 8) continue;
                if (hi == 0xB0 && e->data[0] == 0) {
                    if (e->data[1] == 8) mv_mask |= (uint16_t)(1u << out_ch);
                    else                 mv_mask &= (uint16_t)~(1u << out_ch);
                }
#if STY_FILTER_MEGAVOICE_NOISE
                if ((hi == 0x90 || hi == 0x80) &&
                    (mv_mask & (uint16_t)(1u << out_ch)) &&
                    e->data[0] >= 84)
                    continue;
#else
                (void)mv_mask;
#endif
                if (casm_row && (hi == 0x90 || hi == 0x80)) {
                    int is_drum = (canon == 8 || canon == 9);
                    sty_filter_result_t fr = sty_filter_note(&casm_row[ch], target_chord, e->data[0],
                                                             mute_missing_casm && !is_drum);
                    if (!fr.play) continue;
                    out_data0 = fr.note;
                }
                if (note_open && (hi == 0x90 || hi == 0x80)) {
                    int is_on = (hi == 0x90 && e->data[1] != 0);
                    note_open[out_ch][out_data0] = (unsigned char)is_on;
                }
                if (chan_push(&chans[out_ch], out_tick, new_status, out_data0, e->data[1], e->data_len))
                    return -1;
            } else if (e->kind == SMF_EVENT_SYSEX) {
                smf_status_t st = smf_track_add_sysex(meta_track, out_tick - *meta_prev_tick,
                                                       e->status == 0xF7, e->ext_data, e->ext_len);
                if (st != SMF_OK) return -1;
                *meta_prev_tick = out_tick;
            } else if (e->kind == SMF_EVENT_META &&
                       e->meta_type != SMF_META_MARKER &&
                       e->meta_type != SMF_META_TRACK_NAME &&
                       (e->meta_type != SMF_META_SET_TEMPO ||
                        (casm_row && CONVERT_TEMPO_EVENTS)) &&
                       e->meta_type != SMF_META_TIME_SIGNATURE &&
                       e->meta_type != SMF_META_END_OF_TRACK) {
                /* Copyright/text/etc: preserve, anything structural is
                   handled by the caller instead. */
                smf_status_t st = smf_track_add_meta(meta_track, out_tick - *meta_prev_tick,
                                                      e->meta_type, e->ext_data, e->ext_len);
                if (st != SMF_OK) return -1;
                *meta_prev_tick = out_tick;
            }
        }
    }

    if (note_open && close_at_end) {
        uint32_t end_tick = out_base + (range_end - range_start);
        int ch, note;
        for (ch = 0; ch < 16; ch++) {
            for (note = 0; note < 128; note++) {
                if (!note_open[ch][note]) continue;
                if (chan_push(&chans[ch], end_tick, (uint8_t)(0x80 | ch),
                              (uint8_t)note, 0, 2))
                    return -1;
                note_open[ch][note] = 0;
            }
        }
    }
    return 0;
}

/* Re-emits the setup block's Program Change / Control Change / Pitch
   Bend events (the first setup_count[ch] entries of chans[ch], captured
   right after the initial setup copy - notes are excluded defensively,
   though the setup block shouldn't contain any) at `at_tick`, on top of
   whatever a previous style part left each channel set to.

   This models the newer-instrument ("Tyros4/5") behavior the spec
   documents in 5.1.1.1: "the SInt section is executed every time a
   style section is selected. The effect of this is that the default is
   used in all sections that do not have data at the beginning of the
   section." Older instruments instead let a channel's last setting
   persist across sections until a style part overrides it again - which
   is what simply concatenating sections without this call would give.
   This library picks the newer-instrument behavior as the more broadly
   correct default. */
static int replay_setup(chan_events_t chans[16], const uint32_t setup_count[16], uint32_t at_tick) {
    int ch;
    for (ch = 0; ch < 16; ch++) {
        uint32_t k;
        for (k = 0; k < setup_count[ch]; k++) {
            out_evt_t e = chans[ch].events[k]; /* copy by value: safe across chan_push's realloc */
            uint8_t hi = (uint8_t)(e.status & 0xF0);
            if (hi == 0xC0 || hi == 0xB0 || hi == 0xE0) {
                if (chan_push(&chans[ch], at_tick, e.status, e.data1, e.data2, e.data_len)) return -1;
            }
        }
    }
    return 0;
}

/* Native canonical order - identical to the sty_section_t enum's own
   declaration order (see sty.h). */
static const sty_section_t STY_ORDER_NATIVE[STY_SEC_COUNT] = {
    STY_SEC_INTRO_A, STY_SEC_INTRO_B, STY_SEC_INTRO_C, STY_SEC_INTRO_D,
    STY_SEC_FILL_AA, STY_SEC_MAIN_A, STY_SEC_FILL_BB, STY_SEC_MAIN_B,
    STY_SEC_FILL_CC, STY_SEC_MAIN_C, STY_SEC_FILL_DD, STY_SEC_MAIN_D,
    STY_SEC_FILL_AB, STY_SEC_FILL_BA,
    STY_SEC_ENDING_A, STY_SEC_ENDING_B, STY_SEC_ENDING_C, STY_SEC_ENDING_D
};

/* Experimental "SRA 節奏格式" order - see sty_to_smf_sra()'s doc comment
   in sty.h for what this is and is not claiming. */
static const sty_section_t STY_ORDER_SRA[STY_SEC_COUNT] = {
    STY_SEC_INTRO_A, STY_SEC_MAIN_A, STY_SEC_FILL_AA, STY_SEC_MAIN_B, STY_SEC_FILL_BB, STY_SEC_ENDING_A,
    STY_SEC_INTRO_B, STY_SEC_MAIN_C, STY_SEC_FILL_CC, STY_SEC_MAIN_D, STY_SEC_FILL_DD, STY_SEC_ENDING_B,
    STY_SEC_INTRO_C, STY_SEC_ENDING_C,
    STY_SEC_INTRO_D, STY_SEC_ENDING_D,
    STY_SEC_FILL_AB, STY_SEC_FILL_BA
};

/* STY_ORDER_SRA split into the 18-slot "SRA 節奏格式" skeleton's own 6
   groups (IntroA..EndingA / IntroB..EndingB / IntroC-EndingC /
   IntroD-EndingD / FillInE / Break).  Because sty_to_smf_sra1() repeats
   .STY's 18 slots to fake the 3-chord shape .STL genuinely has - and by
   design, matching how .STL's own emit_container_segments_sra1() has
   always behaved for its own 6 groups (IntroA..EndingA is one group,
   IntroB..EndingB a second, container 2's
   IntroC-EndingC/IntroD-EndingD/FillInE/Break four more) -
   each GROUP's own chord triple must complete before the next group
   starts - never "walk all 18 slots once per chord, chord outermost of
   everything" (which is what a single sty_emit_order_filled() call over
   the whole STY_ORDER_SRA array, repeated 3 times, used to produce). */
static const sty_section_t STY_SRA1_GROUP_1[] = {
    STY_SEC_INTRO_A, STY_SEC_MAIN_A, STY_SEC_FILL_AA, STY_SEC_MAIN_B, STY_SEC_FILL_BB, STY_SEC_ENDING_A
};
static const sty_section_t STY_SRA1_GROUP_2[] = {
    STY_SEC_INTRO_B, STY_SEC_MAIN_C, STY_SEC_FILL_CC, STY_SEC_MAIN_D, STY_SEC_FILL_DD, STY_SEC_ENDING_B
};
static const sty_section_t STY_SRA1_GROUP_3[] = { STY_SEC_INTRO_C, STY_SEC_ENDING_C };
static const sty_section_t STY_SRA1_GROUP_4[] = { STY_SEC_INTRO_D, STY_SEC_ENDING_D };
static const sty_section_t STY_SRA1_GROUP_5[] = { STY_SEC_FILL_AB };
static const sty_section_t STY_SRA1_GROUP_6[] = { STY_SEC_FILL_BA };

static const struct {
    const sty_section_t *order;
    uint32_t count;
} STY_SRA1_GROUPS[6] = {
    { STY_SRA1_GROUP_1, sizeof(STY_SRA1_GROUP_1) / sizeof(STY_SRA1_GROUP_1[0]) },
    { STY_SRA1_GROUP_2, sizeof(STY_SRA1_GROUP_2) / sizeof(STY_SRA1_GROUP_2[0]) },
    { STY_SRA1_GROUP_3, sizeof(STY_SRA1_GROUP_3) / sizeof(STY_SRA1_GROUP_3[0]) },
    { STY_SRA1_GROUP_4, sizeof(STY_SRA1_GROUP_4) / sizeof(STY_SRA1_GROUP_4[0]) },
    { STY_SRA1_GROUP_5, sizeof(STY_SRA1_GROUP_5) / sizeof(STY_SRA1_GROUP_5[0]) },
    { STY_SRA1_GROUP_6, sizeof(STY_SRA1_GROUP_6) / sizeof(STY_SRA1_GROUP_6[0]) }
};

/* ticks-per-bar for sra1_compute_bar_cells()'s bar partitioning and
   PAD_LEADING_BLANK_BAR's one-bar lead-in: derived from the file's own
   time signature (numerator/denominator) and PPQN, defaulting to a
   plain 4/4 bar if no time signature was parsed (see sty->has_timesig) -
   unlike .STL (always a fixed 480-tick "always 4/4" unit regardless of
   declared time signature - see stl.c's STL_BAR_TICKS), a .STY section's
   tick span is its real musical length (see sty_main_lcm()'s own
   comment), so the bar unit here must reflect the real time signature
   instead of a fixed constant. */
static uint32_t sty_ticks_per_bar(const sty_file_t *sty) {
    uint16_t ppqn = smf_division_get_ppqn(sty->midi->division);
    uint32_t numerator = sty->has_timesig ? sty->timesig_data[0] : 4;
    uint32_t den_pow2 = sty->has_timesig ? sty->timesig_data[1] : 2;
    uint32_t ticks_per_beat = ((uint32_t)ppqn * 4u) >> den_pow2;
    uint32_t bar = ticks_per_beat * numerator;
    return bar > 0 ? bar : (uint32_t)ppqn * 4u; /* defensive fallback */
}

/* Common leading setup: new smf_t, meta track, name/timesig/tempo meta,
   "Setup" marker, and the setup block's own content (SFF/SInt
   initialization, copied unrepositioned from tick 0 - see sty.h).
   setup_count[] is left holding each channel's event count right after
   this, the baseline replay_setup() needs. final_remap, if non-NULL, is
   a 16-entry canonical-channel -> output-channel table (see
   STY_SRA1_FINAL_CHANNEL) applied to the setup block's own channels, so
   a later replay_setup() call replays Program Change/CC on the SAME
   channel the main content ends up on; pass NULL for identity (every
   sty_to_smf* variant except sty_to_smf_sra1()). Shared by every
   sty_to_smf* variant. Returns NULL (status in *out_status) on error,
   without touching *out_meta_track. */
static int sty_sra1_write_metadata(const sty_file_t *sty, smf_track_t *meta_track,
                                    uint32_t main_lcm, uint32_t ticks_per_bar);

static smf_t *sty_build_header(const sty_file_t *sty, smf_status_t *out_status,
                                smf_track_t **out_meta_track, chan_events_t chans[16],
                                uint32_t setup_count[16], const uint8_t *final_remap,
                                int convert_manual, uint32_t sra1_main_lcm,
                                uint32_t *current_tick, uint32_t *meta_prev_tick) {
    smf_t *out;
    smf_track_t *meta_track;
    smf_status_t status;
    int ch;

    out = smf_new(1, sty->midi->division);
    if (!out) { if (out_status) *out_status = SMF_ERR_MEMORY; return NULL; }
    meta_track = smf_add_track(out);
    if (!meta_track) { smf_free(out); if (out_status) *out_status = SMF_ERR_MEMORY; return NULL; }

    if (sty->style_name[0]) {
        status = smf_track_add_meta(meta_track, 0, SMF_META_TRACK_NAME,
                                     (const uint8_t *)sty->style_name,
                                     (uint32_t)strlen(sty->style_name));
        if (status != SMF_OK) goto fail;
    }
    if (sty->has_timesig) {
        status = smf_track_add_meta(meta_track, 0, SMF_META_TIME_SIGNATURE, sty->timesig_data, 4);
        if (status != SMF_OK) goto fail;
    }
    if (sty->has_tempo) {
        status = smf_track_add_meta(meta_track, 0, SMF_META_SET_TEMPO, sty->tempo_data, 3);
        if (status != SMF_OK) goto fail;
    }
    status = smf_track_add_meta(meta_track, 0, SMF_META_MARKER, (const uint8_t *)"Setup", 5);
    if (status != SMF_OK) goto fail;

    /* Write Format B SRA metadata at tick 0 before Setup copy_range(),
       because some .STY files contain Setup SysEx/Meta events at tick > 0. */
    if (final_remap) {
        if (sty_sra1_write_metadata(sty, meta_track, sra1_main_lcm, sty_ticks_per_bar(sty))) {
            status = SMF_ERR_MEMORY; goto fail;
        }
    }

    *meta_prev_tick = 0;
    /* The Setup block isn't one of the 18 style parts, so it has no
       per-part channel_remap entry of its own - but CASM's remap rule
       is consistent across every style part within a file. */
    /* final_remap is only ever non-NULL for sty_to_smf_sra1()'s own call
       (see this function's own doc comment) - reused here to scope
       CONVERT_SUB_RHYTHM_EVENTS to --sra 1 only, same as every other
       caller of copy_range() below. convert_manual is this function's
       own caller's choice (1, unconditionally, for sty_to_smf_ordered() -
       no --sra flag/--sra 0; CONVERT_MANUAL_CHANNEL_EVENTS's own value
       for sty_to_smf_sra1() - --sra 1/2) - see copy_range()'s own
       comment for why this moved from a direct macro check to an
       explicit parameter. */
    {
        unsigned char note_open[16][128];
        uint8_t composed[16];
        const uint8_t *setup_remap = final_remap;

        /* final_remap is indexed by CANONICAL channel, so it has to be
           composed on top of CASM's own source->canonical table exactly
           the way sty_emit_order_filled() does for the style content -
           otherwise a Setup event whose source channel is, say, 2 but
           whose canonical channel is 11 (Chord 1) is written to output
           channel final_remap[2] == 2 instead of final_remap[11] == 4.
           The content it is supposed to initialise lands on 4, so the
           initialisation misses it entirely and instead appears on a
           channel that carries nothing - which the SRA engine then
           rejects outright, since 2 is not one of its accompaniment
           channels (it is MBASS).  This is common: a file may map
           source 2 -> Chord 1 and source 4 -> Pad.
           channel_remap[0] is used for the same reason the drop
           test below uses it - CASM's remap rule is per style part in
           principle but one rule per file in practice, see this
           function's own callers. */
        if (final_remap) {
            int c;
            for (c = 0; c < 16; c++)
                composed[c] = final_remap[sty->channel_remap[0][c] & 0x0F];
            setup_remap = composed;
        }

        memset(note_open, 0, sizeof(note_open));
        {
            uint32_t meta_before = meta_track->count;
            if (copy_range(sty->midi->tracks[0], 0, sty->setup_end_tick, 0, setup_remap,
                           sty->channel_remap[0], convert_manual, final_remap && !CONVERT_SUB_RHYTHM_EVENTS,
                           chans, meta_track, meta_prev_tick, NULL, STY_FILTER_CHORD_MAJOR, 0,
                           note_open, 1, 0)) {
                status = SMF_ERR_MEMORY; goto fail;
            }
            if (final_remap) {
                uint32_t mi, ci;
                for (mi = meta_before; mi < meta_track->count; mi++) {
                    meta_track->events[mi].delta_time = 0;
                }
                *meta_prev_tick = 0;
                for (ci = 0; ci < 16; ci++) {
                    uint32_t k;
                    for (k = 0; k < chans[ci].count; k++) chans[ci].events[k].tick = 0;
                }
            }
        }
    }
    /* Starts at the Setup block's own real duration - restored by every
       caller except sty_to_smf_sra1() (--sra 1/2), which explicitly
       discards this right after this function returns and replaces it
       with PAD_LEADING_BLANK_BAR's own fixed one-bar lead-in instead -
       see that macro's own comment for why: nothing of substance lives
       in [0, setup_end_tick) beyond tick 0 itself, so discarding it
       there loses no real content. Left as
       setup_end_tick here (not 0) because no --sra flag/--sra 0 no
       longer get ANY lead-in padding (by design
       requirement), and starting them at 0 instead of setup_end_tick
       would make their first section's real content overlap the same
       tick as the Setup block's own Program Change/Control Change
       events - a real regression this straightforward discard would
       otherwise introduce silently. */
    *current_tick = sty->setup_end_tick;
    for (ch = 0; ch < 16; ch++) setup_count[ch] = chans[ch].count;

    *out_meta_track = meta_track;
    return out;

fail:
    smf_free(out);
    if (out_status) *out_status = status;
    return NULL;
}

/* Every recognized style part present in the file, exactly once, in the
   order given (no repetition, no live transposition - see sty.h). Each
   style part's channels are first reset to the setup block's Program
   Change/CC/Pitch Bend values (see replay_setup()) before that part's
   own recorded events are appended, so a part that doesn't redeclare its
   instrument/volume doesn't inherit whatever a previous part happened to
   leave behind. label_suffix is appended to every marker's text as-is
   (e.g. " (Major)" for sty_to_smf_sra1()'s chord copies; "" for a plain
   single pass). Shared by sty_to_smf_ordered() and sty_to_smf_sra1(). */
static smf_status_t sty_emit_order(const sty_file_t *sty, const sty_section_t *order,
                                    const char *label_suffix, smf_track_t *meta_track,
                                    chan_events_t chans[16], const uint32_t setup_count[16],
                                    uint32_t *current_tick, uint32_t *meta_prev_tick) {
    const smf_track_t *src = sty->midi->tracks[0];
    int pos;

    for (pos = 0; pos < STY_SEC_COUNT; pos++) {
        sty_section_t idx = order[pos];
        const sty_section_range_t *r = &sty->sections[idx];
        uint32_t delta;
        char label[80];
        smf_status_t status;

        if (!r->present || r->end_tick <= r->start_tick) continue;

        snprintf(label, sizeof(label), "%s%s", sty_section_name(idx), label_suffix);
        delta = *current_tick - *meta_prev_tick;
        status = smf_track_add_meta(meta_track, delta, SMF_META_MARKER,
                                     (const uint8_t *)label, (uint32_t)strlen(label));
        if (status != SMF_OK) return status;
        *meta_prev_tick = *current_tick;

        if (replay_setup(chans, setup_count, *current_tick)) return SMF_ERR_MEMORY;
        /* This function is only ever used by sty_to_smf()/sty_to_smf_sra()
           (native/stage 0) - never --sra 1 - so CONVERT_SUB_RHYTHM_EVENTS
           never applies here regardless of its value, and (per the
           design) neither does
           CONVERT_MANUAL_CHANNEL_EVENTS - convert_manual is passed as 1
           unconditionally, so a manual-channel event is always kept
           here regardless of that macro's value. */
        {
            unsigned char note_open[16][128];
            memset(note_open, 0, sizeof(note_open));
            if (copy_range(src, r->start_tick, r->end_tick, *current_tick, sty->channel_remap[idx],
                           sty->channel_remap[idx], 1, 0, chans, meta_track, meta_prev_tick,
                           NULL, STY_FILTER_CHORD_MAJOR, 0, note_open, 1, 0)) {
                return SMF_ERR_MEMORY;
            }
        }
        *current_tick += (r->end_tick - r->start_tick);
    }
    return SMF_OK;
}

/* Common trailing per-channel track emission. name_source, if non-NULL,
   is a 16-entry table (see STY_SRA1_NAME_SOURCE) giving, for each output
   channel, which channel's channel_label/default-name to show instead -
   needed after a final_remap has moved content onto a different channel
   than the one channel_label[]/sty_channel_default_name() were indexed
   for; pass NULL to label a channel from its own index (every
   sty_to_smf* variant except sty_to_smf_sra1()). Shared by every
   sty_to_smf* variant. */
static smf_status_t sty_finish_tracks(const sty_file_t *sty, smf_t *out, chan_events_t chans[16],
                                       const uint8_t *name_source) {
    int ch;
    for (ch = 0; ch < 16; ch++) {
        smf_track_t *track;
        uint32_t prev_tick, k;
        const char *name;
        smf_status_t status;
        int label_ch = name_source ? name_source[ch] : ch;

        if (chans[ch].count == 0) continue;

        track = smf_add_track(out);
        if (!track) return SMF_ERR_MEMORY;

        name = sty->channel_label[label_ch].name[0] ? sty->channel_label[label_ch].name
                                                     : sty_channel_default_name(label_ch);
        if (name[0]) {
            status = smf_track_add_meta(track, 0, SMF_META_TRACK_NAME,
                                         (const uint8_t *)name, (uint32_t)strlen(name));
            if (status != SMF_OK) return status;
        }

        prev_tick = 0;
        for (k = 0; k < chans[ch].count; k++) {
            const out_evt_t *ev = &chans[ch].events[k];
            status = smf_track_add_midi(track, ev->tick - prev_tick, ev->status, ev->data1,
                                         ev->data_len == 2 ? ev->data2 : 0);
            if (status != SMF_OK) return status;
            prev_tick = ev->tick;
        }
    }
    return SMF_OK;
}

static smf_t *sty_to_smf_ordered(const sty_file_t *sty, smf_status_t *out_status,
                                  const sty_section_t *order, int discard_setup_length) {
    smf_status_t status = SMF_OK;
    smf_t *out = NULL;
    smf_track_t *meta_track = NULL;
    chan_events_t chans[16];
    uint32_t setup_count[16];
    uint32_t meta_prev_tick = 0, current_tick = 0;
    int ch;

    if (!sty || !sty->midi || sty->midi->ntrks == 0) { status = SMF_ERR_ARG; goto done; }
    memset(chans, 0, sizeof(chans));

    /* convert_manual=1: by design requirement,
       CONVERT_MANUAL_CHANNEL_EVENTS only gates --sra 1/2 now - no
       --sra flag/--sra 0 always keep manual-channel events. */
    out = sty_build_header(sty, &status, &meta_track, chans, setup_count, NULL, 1, 0,
                            &current_tick, &meta_prev_tick);
    if (!out) goto done;
    /* By design, --sra 0 now behaves exactly
       like --sra 1/2 for this pair of steps (discard_setup_length=1,
       passed by sty_to_smf_sra()): step 1 (discarding
       sty_build_header()'s own setup_end_tick starting point) is
       unconditional, and step 2 (adding PAD_LEADING_BLANK_BAR's own one
       real bar on top) follows exactly the same macro check
       sty_to_smf_sra1() uses - see that macro's own comment and
       sty_to_smf_sra1()'s own identical pair of statements, which this
       mirrors exactly. Without step 2, step 1 alone would make this
       section's own replay_setup() call land at the exact same tick
       (0) as the Setup block's own real content, which sits entirely
       at tick 0, producing a redundant duplicate.
       sty_to_smf() (no --sra flag) passes discard_setup_length=0, so it
       alone keeps setup_end_tick as its starting point and never pads,
       unchanged. */
    if (discard_setup_length) {
        current_tick = 0;
        if (PAD_LEADING_BLANK_BAR) current_tick += sty_ticks_per_bar(sty);
    }

    status = sty_emit_order(sty, order, "", meta_track, chans, setup_count,
                             &current_tick, &meta_prev_tick);
    if (status != SMF_OK) goto done;

    status = sty_finish_tracks(sty, out, chans, NULL);

done:
    for (ch = 0; ch < 16; ch++) free(chans[ch].events);
    if (status != SMF_OK && out) { smf_free(out); out = NULL; }
    if (out_status) *out_status = status;
    return out;
}

smf_t *sty_to_smf(const sty_file_t *sty, smf_status_t *out_status) {
    return sty_to_smf_ordered(sty, out_status, STY_ORDER_NATIVE, 0);
}

/* discard_setup_length=1: by design requirement, --sra 0
   unconditionally discards sty_build_header()'s own setup_end_tick
   starting point (step 1), same as --sra 1/2 - but, unlike --sra 1/2,
   never adds PAD_LEADING_BLANK_BAR's own one-bar lead-in on top (step
   2 - that stays --sra 1/2 only), so --sra 0's own sections simply
   start at tick 0 (right where the Setup block's own tick-0 content
   already sits), not at setup_end_tick and not padded by a further
   bar. sty_to_smf() (no --sra flag) passes 0, keeping setup_end_tick
   as its own starting point, completely unchanged. */
smf_t *sty_to_smf_sra(const sty_file_t *sty, smf_status_t *out_status) {
    return sty_to_smf_ordered(sty, out_status, STY_ORDER_SRA, 1);
}

/* SRA stage 1's own channel assignment, applied on top of whatever
   canonical destination channel sty->channel_remap[] already resolved a
   style part to (see sty_emit_order_filled() and sty_to_smf_sra1()) -
   used ONLY by those, never by sty_to_smf()/sty_to_smf_sra(). Indexed by
   the CANONICAL 0-based channel (8=Sub Rhythm .. 15=Phrase 2, see
   sty_channel_default_name()); every other index is identity, since
   channels 0-7 never carry note content anyway and Sub Rhythm/Rhythm were not asked to move.
   User-specified (1-based MIDI channel numbers): Bass=2 (matching
   stl.c's channel_for_part_sra1() - this was initially specified as
   for .STL, then confirmed wanting the same for .STY once asked),
   Chord 1=5, Chord 2=6, Pad=7, Sub Rhythm=9 (unchanged), Rhythm=10
   (unchanged), Phrase 1=12, Phrase 2=13. Bass's final channel 1 (0-based)
   collides with manual channel 2's own identity slot, same situation as
   Chord 1/Chord 2/Pad colliding with manual channels 5/6/7 - neutralized
   the same way, by CONVERT_MANUAL_CHANNEL_EVENTS defaulting to 0 (drop
   manual-channel content). */
static const uint8_t STY_SRA1_FINAL_CHANNEL[16] = {
    0, 1, 2, 3, 4, 5, 6, 7,   /* 0-7: manual channels, identity */
    8,                         /* 8:  Sub Rhythm -> 9 (1-based), unchanged */
    9,                         /* 9:  Rhythm -> 10 (1-based), unchanged */
    1,                         /* 10: Bass -> 2 (1-based) */
    4,                         /* 11: Chord 1 -> 5 (1-based) */
    5,                         /* 12: Chord 2 -> 6 (1-based) */
    6,                         /* 13: Pad -> 7 (1-based) */
    11,                        /* 14: Phrase 1 -> 12 (1-based) */
    12                         /* 15: Phrase 2 -> 13 (1-based) */
};

/* The inverse of STY_SRA1_FINAL_CHANNEL, restricted to the 8
   accompaniment channels (8-15) - used ONLY to label a track AFTER
   remapping (see sty_finish_tracks()): sty->channel_label[]/
   sty_channel_default_name() were populated using the ORIGINAL
   (canonical) channel index, so naming track N directly from
   channel_label[N] would show the part that USED to live on channel N,
   not the one that actually got moved there (e.g. output channel 4 now
   carries Chord 1, not whatever - if anything - was already on manual
   channel 4). Index 0, 2-3, and 13-15 map to themselves: manual channels
   never carry real content, and 13/14/15 are structurally empty after
   the remap (everything that lived there moved to 4/5/6), so identity
   is a safe, inert fallback for them. Index 1 is Bass's new destination
   (not identity anymore, now that Bass moves there too - see
   STY_SRA1_FINAL_CHANNEL's own comment). */
static const uint8_t STY_SRA1_NAME_SOURCE[16] = {
    0, 10, 2, 3,   /* 0: identity (manual, never named); 1: Bass's old index; 2-3: identity */
    11, 12, 13,    /* 4: Chord 1's old index; 5: Chord 2's; 6: Pad's */
    7,             /* 7: identity (manual, never named) */
    8, 9, 10,      /* 8-10: Sub Rhythm/Rhythm/Bass - 10 is now structurally
                      empty post-remap (Bass moved to 1), identity is a
                      safe, inert fallback */
    14, 15,        /* 11: Phrase 1's old index; 12: Phrase 2's */
    13, 14, 15     /* 13-15: identity (structurally empty post-remap) */
};

#if SRA1_MAIN_LCM
static uint32_t sty_gcd_u32(uint32_t a, uint32_t b) {
    while (b != 0) { uint32_t t = b; b = a % b; a = t; }
    return a;
}

static uint32_t sty_lcm_u32(uint32_t a, uint32_t b) {
    if (a == 0) return b;
    if (b == 0) return a;
    return a / sty_gcd_u32(a, b) * b;
}
#endif

/* The LCM, in raw ticks, of whichever of Main A/B/C/D are present - see
   sty_emit_order_filled(). Unlike .STL's declared_bars, a .STY section's
   length IS its actual tick span (end_tick - start_tick, no separate
   declared value that could disagree with it), so every value folded
   into this LCM always divides it evenly by construction - there is no
   ".STL 空白非倍數"-style failure mode to validate against here. */
static uint32_t sty_main_lcm(const sty_file_t *sty) {
#if SRA1_MAIN_LCM
    static const sty_section_t MAIN_SECS[4] = {
        STY_SEC_MAIN_A, STY_SEC_MAIN_B, STY_SEC_MAIN_C, STY_SEC_MAIN_D
    };
    uint32_t lcm = 0;
    int i;
    for (i = 0; i < 4; i++) {
        const sty_section_range_t *r = &sty->sections[MAIN_SECS[i]];
        if (!r->present || r->end_tick <= r->start_tick) continue;
        lcm = sty_lcm_u32(lcm, r->end_tick - r->start_tick);
    }
    return lcm;
#else
    (void)sty;
    return 0;
#endif
}

/* One channel's Bank Select/Program Change/Volume/Pan state - see
   emit_part_bars_sra1() in stl.c for the identical STL-side struct/
   concept this mirrors. -1 in program/bank_msb/bank_lsb means "never set
   yet", so there is nothing to refresh with; volume/pan are always a
   concrete value (GM defaults 100/64 when never set - see
   SRA1_REFRESH_VOLUME_PER_BAR/SRA1_REFRESH_PAN_PER_BAR's own comment),
   never -1. */
typedef struct {
    int program;
    int bank_msb;
    int bank_lsb;
    int volume;
    int pan;
    int expression;
} sra1_patch_t;

/* Pushes a SRA1_REFRESH_PATCH_PER_BAR fill at `tick` on output channel
   `ch`: Bank Select (CC#0/CC#32, only the components actually known)
   followed by Program Change, reflecting *st as-is. No-op if
   st->program is still -1. See stl.c's sra1_push_patch_fill() - same
   logic, adapted to chan_push()'s signature (data_len: 1 for Program
   Change, 2 for Control Change). */
static int sra1_push_patch_fill(chan_events_t *c, uint32_t tick, uint8_t ch, const sra1_patch_t *st) {
    if (st->program < 0) return 0;
    if (st->bank_msb >= 0 &&
        chan_push(c, tick, (uint8_t)(0xB0 | ch), (uint8_t)MIDI_CC_BANK_SELECT_MSB,
                  (uint8_t)st->bank_msb, 2)) return -1;
    if (st->bank_lsb >= 0 &&
        chan_push(c, tick, (uint8_t)(0xB0 | ch), (uint8_t)MIDI_CC_BANK_SELECT_LSB,
                  (uint8_t)st->bank_lsb, 2)) return -1;
    return chan_push(c, tick, (uint8_t)(0xC0 | ch), (uint8_t)st->program, 0, 1);
}

/* Pushes a SRA1_RESET_PITCH_BEND_PER_BAR fill: Pitch Bend back to its
   14-bit CENTER value (8192 = LSB 0x00/MSB 0x40) - see stl.c's
   sra1_push_pb_reset(). Unconditional - doesn't depend on any tracked
   state. */
static int sra1_push_pb_reset(chan_events_t *c, uint32_t tick, uint8_t ch) {
    return chan_push(c, tick, (uint8_t)(0xE0 | ch), 0x00, 0x40, 2);
}

/* Pushes a SRA1_RESET_MODULATION_PER_BAR fill: Modulation (CC#1) back to
   0 - see stl.c's sra1_push_mod_reset(). Unconditional, same reasoning
   as the Pitch Bend reset above. */
static int sra1_push_mod_reset(chan_events_t *c, uint32_t tick, uint8_t ch) {
    return chan_push(c, tick, (uint8_t)(0xB0 | ch), (uint8_t)MIDI_CC_MODULATION, 0, 2);
}

/* Pushes a SRA1_REFRESH_VOLUME_PER_BAR fill: Control Change #7 (Volume)
   reflecting st->volume as-is - see stl.c's sra1_push_volume_fill().
   Never a no-op - st->volume is never -1 (see sra1_patch_t's comment). */
static int sra1_push_volume_fill(chan_events_t *c, uint32_t tick, uint8_t ch, const sra1_patch_t *st) {
    return chan_push(c, tick, (uint8_t)(0xB0 | ch), (uint8_t)MIDI_CC_VOLUME, (uint8_t)st->volume, 2);
}

/* Pushes a SRA1_REFRESH_PAN_PER_BAR fill: Control Change #10 (Pan)
   reflecting st->pan as-is - see stl.c's sra1_push_pan_fill(). Same
   "never a no-op" reasoning as sra1_push_volume_fill() above. */
static int sra1_push_pan_fill(chan_events_t *c, uint32_t tick, uint8_t ch, const sra1_patch_t *st) {
    return chan_push(c, tick, (uint8_t)(0xB0 | ch), (uint8_t)MIDI_CC_PAN, (uint8_t)st->pan, 2);
}

/* Pushes a SRA1_REFRESH_EXPRESSION_PER_BAR fill: Control Change #11
   (Expression) reflecting st->expression as-is - see stl.c's
   sra1_push_expression_fill(). Same "never a no-op" reasoning as
   sra1_push_volume_fill()/sra1_push_pan_fill() above. */
static int sra1_push_expression_fill(chan_events_t *c, uint32_t tick, uint8_t ch, const sra1_patch_t *st) {
    return chan_push(c, tick, (uint8_t)(0xB0 | ch), (uint8_t)MIDI_CC_EXPRESSION, (uint8_t)st->expression, 2);
}

/* Pushes a SRA1_INCLUDE_GCV_PER_BAR marker: a Control Change on this
   output channel, MIDI_CC_SRA_GCV, value OFF/ON - see that macro's own
   comment, and stl.c's identical sra1_push_gcv(). Always pushed, never
   skipped - GCV has no real on-disk counterpart to collide with.

   It used to be a Sequencer-Specific (FF 7F) meta event with payload
   ASCII "GCV" + a state byte. A meta event carries no channel of its
   own, so stage 2's merge into SMF format 0 left every channel's
   markers interleaved and indistinguishable - and .STY really does put
   on and off at the same tick on different channels (the RTR rule
   above is per output channel), so that was real data loss. A Control
   Change carries its channel in the status byte. */
static int sra1_push_sra_cc(chan_events_t *c, uint32_t tick, uint8_t ch, uint8_t cc, uint8_t val) {
    return chan_push(c, tick, (uint8_t)(0xB0 | ch), cc, val, 2);
}

/* Per (output channel, bar) snapshot within one section's own source
   content: the patch state effective for (the bulk of) that bar, and
   whether a real head-tick event of each kind already covers that bar
   on that channel (see sra1_compute_bar_cells() below). */
typedef struct {
    sra1_patch_t state;
    int has_patch, has_pb, has_mod, has_volume, has_pan, has_expression;
} sra1_bar_cell_t;

/* Computes bar_cells[channel*num_bars + bar] for one section's own
   [range_start, range_end) source content, starting every channel from
   `entering` (see sty_emit_order_filled(): this is always the Setup
   block's own fixed per-channel state - replay_setup() resets every
   channel to exactly that at the start of EVERY section, modeling the
   "SInt re-executed every section" hardware behavior sty.h documents -
   so there is no cross-section carry to thread here, unlike .STL's
   per-container-persistent carry[] in emit_part_bars_sra1(): a .STY
   section's own fill decisions only ever depend on the Setup block's
   fixed values and this section's own real content, never on what any
   earlier section did).

   This is computed ONCE per section, independent of `reps`: STY's Main-
   LCM repeat (see sty_emit_order_filled()'s reps loop), unlike .STL's,
   re-copies this section's real source events via copy_range() for
   EVERY repeat - so whether a given bar/channel already has a real head
   event, and what the fill value should be there, is identical across
   every repeat and needs computing only once (mirroring the ORIGINAL
   section's own per-bar pattern into every later repeat exactly like
   .STL's bar_state[] does, but without needing a separate mirroring
   step - every repeat's copy_range() call already reproduces the same
   real events at the same relative bars, so applying these same cells
   to each repeat's fill pass achieves the same effect).

   remap is the (possibly final_remap-composed) channel table this
   section's copy_range() calls use, so a cell's channel index here
   always matches an actual output channel. canonical_remap is the SAME
   uncomposed per-style-part table copy_range() now also takes (see its
   own comment for why this must be separate from `remap`) - a manual-
   channel (CANONICAL channel 0-7, not raw source channel - see
   copy_range()'s comment for why that distinction matters) event is
   skipped here exactly as copy_range() itself skips it when
   CONVERT_MANUAL_CHANNEL_EVENTS is false, and likewise a Sub Rhythm
   (canonical channel 8) event is skipped here whenever
   CONVERT_SUB_RHYTHM_EVENTS is false - unconditionally, not behind a
   parameter the way copy_range()'s own drop_sub_rhythm is, since this
   function is only ever called from sty_emit_order_filled() (--sra 1),
   same scoping CONVERT_SUB_RHYTHM_EVENTS's own comment documents.
   Otherwise a dropped event that never actually reached the output
   would still count as a real head event here, wrongly suppressing a
   fill that should have run. Returns NULL on allocation failure. */
static sra1_bar_cell_t *sra1_compute_bar_cells(const smf_track_t *src, uint32_t range_start,
                                                uint32_t range_end, uint32_t ticks_per_bar,
                                                const uint8_t *remap, const uint8_t *canonical_remap,
                                                const sra1_patch_t entering[16],
                                                uint32_t num_bars) {
    sra1_bar_cell_t *cells = malloc((size_t)16 * num_bars * sizeof(sra1_bar_cell_t));
    sra1_patch_t running[16];
    uint32_t idx = 0, abs_tick = 0, b;
    int c;
    if (!cells) return NULL;
    for (c = 0; c < 16; c++) running[c] = entering[c];

    while (idx < src->count) {
        abs_tick += src->events[idx].delta_time;
        if (abs_tick >= range_start) break;
        idx++;
    }

    for (b = 0; b < num_bars; b++) {
        uint32_t bar_start = range_start + b * ticks_per_bar;
        uint32_t bar_end = (bar_start + ticks_per_bar < range_end) ? bar_start + ticks_per_bar : range_end;

        for (c = 0; c < 16; c++) {
            cells[c * num_bars + b].has_patch = 0;
            cells[c * num_bars + b].has_pb = 0;
            cells[c * num_bars + b].has_mod = 0;
            cells[c * num_bars + b].has_volume = 0;
            cells[c * num_bars + b].has_pan = 0;
            cells[c * num_bars + b].has_expression = 0;
        }

        while (idx < src->count && abs_tick < range_end && abs_tick == bar_start) {
            const smf_event_t *e = &src->events[idx];
            int ch0 = e->status & 0x0F;
            int canon0 = canonical_remap ? (canonical_remap[ch0] & 0x0F) : ch0;
            if (e->kind == SMF_EVENT_MIDI &&
                (CONVERT_MANUAL_CHANNEL_EVENTS || canon0 >= 8) &&
                (CONVERT_SUB_RHYTHM_EVENTS || canon0 != 8)) {
                int ch = ch0;
                int out_ch = remap ? (remap[ch] & 0x0F) : ch;
                uint8_t hi = (uint8_t)(e->status & 0xF0);
                if (hi == 0xC0) {
                    running[out_ch].program = e->data[0];
                    cells[out_ch * num_bars + b].has_patch = 1;
                } else if (hi == 0xB0 && e->data[0] == MIDI_CC_BANK_SELECT_MSB) {
                    running[out_ch].bank_msb = e->data[1];
                    cells[out_ch * num_bars + b].has_patch = 1;
                } else if (hi == 0xB0 && e->data[0] == MIDI_CC_BANK_SELECT_LSB) {
                    running[out_ch].bank_lsb = e->data[1];
                    cells[out_ch * num_bars + b].has_patch = 1;
                } else if (hi == 0xB0 && e->data[0] == MIDI_CC_MODULATION) {
                    cells[out_ch * num_bars + b].has_mod = 1;
                } else if (hi == 0xB0 && e->data[0] == MIDI_CC_VOLUME) {
                    running[out_ch].volume = e->data[1];
                    cells[out_ch * num_bars + b].has_volume = 1;
                } else if (hi == 0xB0 && e->data[0] == MIDI_CC_PAN) {
                    running[out_ch].pan = e->data[1];
                    cells[out_ch * num_bars + b].has_pan = 1;
                } else if (hi == 0xB0 && e->data[0] == MIDI_CC_EXPRESSION) {
                    running[out_ch].expression = e->data[1];
                    cells[out_ch * num_bars + b].has_expression = 1;
                } else if (hi == 0xE0) {
                    cells[out_ch * num_bars + b].has_pb = 1;
                }
            }
            idx++;
            if (idx < src->count) abs_tick += src->events[idx].delta_time;
        }

        for (c = 0; c < 16; c++) cells[c * num_bars + b].state = running[c];

        while (idx < src->count && abs_tick < bar_end) {
            const smf_event_t *e = &src->events[idx];
            int ch1 = e->status & 0x0F;
            int canon1 = canonical_remap ? (canonical_remap[ch1] & 0x0F) : ch1;
            if (e->kind == SMF_EVENT_MIDI &&
                (CONVERT_MANUAL_CHANNEL_EVENTS || canon1 >= 8) &&
                (CONVERT_SUB_RHYTHM_EVENTS || canon1 != 8)) {
                int ch = ch1;
                int out_ch = remap ? (remap[ch] & 0x0F) : ch;
                uint8_t hi = (uint8_t)(e->status & 0xF0);
                if (hi == 0xC0) running[out_ch].program = e->data[0];
                else if (hi == 0xB0 && e->data[0] == MIDI_CC_BANK_SELECT_MSB) running[out_ch].bank_msb = e->data[1];
                else if (hi == 0xB0 && e->data[0] == MIDI_CC_BANK_SELECT_LSB) running[out_ch].bank_lsb = e->data[1];
                else if (hi == 0xB0 && e->data[0] == MIDI_CC_VOLUME) running[out_ch].volume = e->data[1];
                else if (hi == 0xB0 && e->data[0] == MIDI_CC_PAN) running[out_ch].pan = e->data[1];
                else if (hi == 0xB0 && e->data[0] == MIDI_CC_EXPRESSION) running[out_ch].expression = e->data[1];
            }
            idx++;
            if (idx < src->count) abs_tick += src->events[idx].delta_time;
        }
    }
    return cells;
}

/* Like sty_emit_order() (see its own header comment for the shared
   parts), except a Main-type section (Main A/B/C/D) is additionally
   looped as a whole to main_lcm ticks instead of just its own span, so
   every Main section in the output ends up the same length - the .STY
   analogue of .STL stage 1's "MainA/B/C/D expanded to their LCM" rule. .STY has no analogue of .STL stage 1's OTHER rule
   (per-part blank-measure filling): a .STY section has no per-channel
   declared length separate from its own tick span, so there is nothing
   to fill within a single section - see this library's answer to "那幫
   我實作第2種填補" for why only this one rule carries over. final_remap,
   if non-NULL, is a 16-entry canonical-channel -> output-channel table
   (see STY_SRA1_FINAL_CHANNEL) composed ON TOP OF sty->channel_remap[]'s
   own per-style-part remap - a style part's source channel is first
   resolved to its canonical destination channel exactly as
   sty_emit_order() would, then that canonical channel is looked up in
   final_remap for the real output channel; pass NULL for identity (no
   caller other than sty_to_smf_sra1() needs this). setup_state/
   ticks_per_bar drive the SRA1_REFRESH_PATCH_PER_BAR/
   SRA1_RESET_PITCH_BEND_PER_BAR/SRA1_RESET_MODULATION_PER_BAR/
   SRA1_REFRESH_VOLUME_PER_BAR/SRA1_REFRESH_PAN_PER_BAR/
   SRA1_REFRESH_EXPRESSION_PER_BAR "每小節開頭補值" fills (see
   sra1_compute_bar_cells()'s own comment for why every section restarts
   from setup_state rather than carrying state across sections).
   order_count is how many of `order`'s own entries to actually walk (so
   a caller can pass one of the STY_SRA1_GROUP_* sub-arrays below instead
   of the full 18-entry STY_ORDER_SRA, when it wants only one "group" of
   the 18-slot skeleton per call - see sty_to_smf_sra1()'s own comment
   for why). setup_has_patch/pb/mod/volume/pan/expression flag, per channel,
   whether the Setup block itself already has an event of that kind -
   needed because replay_setup() (called once above, at this section's
   very first tick - NOT re-called per repeat) already pushes those exact
   events at that exact tick, straight into chans[], bypassing `src`
   entirely - so sra1_compute_bar_cells()'s own has_patch/has_pb/has_mod/
   has_volume/has_pan/has_expression flags (which only ever look at
   `src`) can't see them and would otherwise insert a redundant duplicate
   fill on top of what replay_setup() just pushed. This only matters for
   rep 0's bar 0 (the one tick replay_setup() actually fires at) - see
   below. */
static smf_status_t sty_emit_order_filled(const sty_file_t *sty, const sty_section_t *order,
                                           uint32_t order_count,
                                           const char *label_suffix, sty_filter_chord_t target_chord,
                                           uint32_t main_lcm,
                                           const uint8_t *final_remap,
                                           smf_track_t *meta_track, chan_events_t chans[16],
                                           const uint32_t setup_count[16],
                                           const sra1_patch_t setup_state[16], uint32_t ticks_per_bar,
                                           const int setup_has_patch[16], const int setup_has_pb[16],
                                           const int setup_has_mod[16], const int setup_has_volume[16],
                                           const int setup_has_pan[16], const int setup_has_expression[16],
                                           uint32_t *current_tick, uint32_t *meta_prev_tick) {
    const smf_track_t *src = sty->midi->tracks[0];
    int pos;
    int fillable[16]; /* which OUTPUT channels the "每小節開頭補值" fills
        are allowed to touch at all - see below */

    /* When CONVERT_MANUAL_CHANNEL_EVENTS is false (the default),
       copy_range() drops every manual-channel (source 0-7) event, so a
       manual channel's own OUTPUT slot (its identity destination,
       canonical == output) never receives any real content - but that
       output channel number can ALSO be a real accompaniment
       destination (e.g. output channel 4 is both manual channel 4's own
       identity AND Chord 1's STY_SRA1_FINAL_CHANNEL destination - the
       exact collision this macro was added to resolve). A channel index
       alone can't tell those two cases apart, so this computes which
       output channels an ACCOMPANIMENT canonical channel (8-15) - the
       only ones copy_range() ever actually writes when
       CONVERT_MANUAL_CHANNEL_EVENTS is false - maps to via final_remap,
       and only those get filled; the rest would otherwise get an
       unconditional Pitch Bend/Modulation reset pushed onto a channel
       copy_range() never writes anything else to at all. */
    {
        int c;
        for (c = 0; c < 16; c++) fillable[c] = CONVERT_MANUAL_CHANNEL_EVENTS ? 1 : 0;
        if (!CONVERT_MANUAL_CHANNEL_EVENTS) {
            for (c = 8; c < 16; c++) fillable[final_remap ? (final_remap[c] & 0x0F) : c] = 1;
        }
    }

    for (pos = 0; pos < (int)order_count; pos++) {
        sty_section_t idx = order[pos];
        const sty_section_range_t *r = &sty->sections[idx];
        uint32_t delta, seg_ticks, target_ticks, reps, rep, num_bars, b;
        char label[80];
        smf_status_t status;
        const uint8_t *remap;
        const uint8_t *canonical;
        uint8_t composed[16];
        uint8_t casm_src_for_output[16];
        sra1_bar_cell_t *cells;
        unsigned char note_open[16][128];
        int is_main = (idx == STY_SEC_MAIN_A || idx == STY_SEC_MAIN_B ||
                       idx == STY_SEC_MAIN_C || idx == STY_SEC_MAIN_D);

        if (!r->present || r->end_tick <= r->start_tick) continue;
        seg_ticks = r->end_tick - r->start_tick;
        target_ticks = (is_main && main_lcm > 0) ? main_lcm : seg_ticks;

        snprintf(label, sizeof(label), "%s%s", sty_section_name(idx), label_suffix);
        delta = *current_tick - *meta_prev_tick;
        status = smf_track_add_meta(meta_track, delta, SMF_META_MARKER,
                                     (const uint8_t *)label, (uint32_t)strlen(label));
        if (status != SMF_OK) return status;
        *meta_prev_tick = *current_tick;

        if (replay_setup(chans, setup_count, *current_tick)) return SMF_ERR_MEMORY;

        canonical = sty->channel_remap[idx];
        remap = canonical;
        if (final_remap) {
            int c;
            for (c = 0; c < 16; c++) composed[c] = final_remap[remap[c] & 0x0F];
            remap = composed;
        }

        /* Reverse of remap[] above (source channel -> output channel),
           needed below to look up this OUTPUT channel's own CASM entry
           (sty->casm[idx][], indexed by SOURCE channel - see sty.h) for
           SRA1_INCLUDE_GCV_PER_BAR's own RTR check. 0xFF = no source
           channel maps here (an output channel nothing in this style
           part's own channel_remap ever targets) - casm_for_output()
           below then looks up nothing and gcv defaults to off, same as
           any other CASM-absent channel. If more than one source channel
           composes to the same output (legal, if unusual), the last one
           found wins - same "last write wins" convention channel_label/
           casm themselves already use (see parse_cseg()). */
        {
            int c;
            for (c = 0; c < 16; c++) casm_src_for_output[c] = 0xFF;
            for (c = 0; c < 16; c++) casm_src_for_output[remap[c] & 0x0F] = (uint8_t)c;
        }

        num_bars = (seg_ticks + ticks_per_bar - 1) / ticks_per_bar;
        if (num_bars == 0) num_bars = 1;
        cells = sra1_compute_bar_cells(src, r->start_tick, r->end_tick, ticks_per_bar,
                                        remap, canonical, setup_state, num_bars);
        if (!cells) return SMF_ERR_MEMORY;

        /* Fresh per section occurrence (this is the segment/repeat-group
           granularity the "no stuck notes" guarantee applies at - see
           copy_range()'s own comment) - carried across every bar/rep
           copy_range() call below for THIS occurrence only, cleared by
           each rep's own close_at_end=1 call before the next rep (or the
           next pos iteration's own fresh memset here) ever reuses it. */
        memset(note_open, 0, sizeof(note_open));

        /* main_lcm is built from these very sections' own seg_ticks, so
           target_ticks % seg_ticks == 0 always holds for a Main section -
           reps is only ever 1 for a non-Main one, where target_ticks ==
           seg_ticks by definition above. */
        reps = (target_ticks % seg_ticks == 0) ? target_ticks / seg_ticks : 1;
        for (rep = 0; rep < reps; rep++) {
            uint32_t rep_base = *current_tick + rep * seg_ticks;

            /* One copy_range() call PER BAR, each one immediately
               preceded by that bar's own fill (when needed) - NOT one
               call for the whole section followed by a separate fill
               pass: chan_push()/chans[] have no sort step (see their
               own comment) and rely entirely on every push landing in
               non-decreasing tick order. A single whole-section
               copy_range() already appends every later bar's real
               events before a separate fill pass could insert an
               earlier bar's (earlier-tick) fill behind them - producing
               a decreasing tick that turns into a huge underflowed
               delta_time downstream. Splitting into one copy_range()
               per bar, with that bar's fill pushed right before it,
               keeps every push in the same non-decreasing tick order
               copy_range()'s own single-call form already relied on. */
            for (b = 0; b < num_bars; b++) {
                uint32_t bar_tick = rep_base + b * ticks_per_bar;
                uint32_t bar_src_start = r->start_tick + b * ticks_per_bar;
                uint32_t bar_src_end = (bar_src_start + ticks_per_bar < r->end_tick)
                                           ? bar_src_start + ticks_per_bar : r->end_tick;
                int c;
                int is_first_tick = (rep == 0 && b == 0); /* the one tick
                    replay_setup() itself just fired at, above - see this
                    function's own doc comment */

                for (c = 0; c < 16; c++) {
                    const sra1_bar_cell_t *cell = &cells[(uint32_t)c * num_bars + b];
                    int has_patch, has_pb, has_mod, has_volume, has_pan, has_expression;
                    if (!fillable[c]) continue;
                    has_patch = cell->has_patch || (is_first_tick && setup_has_patch[c]);
                    has_pb = cell->has_pb || (is_first_tick && setup_has_pb[c]);
                    has_mod = cell->has_mod || (is_first_tick && setup_has_mod[c]);
                    has_volume = cell->has_volume || (is_first_tick && setup_has_volume[c]);
                    has_pan = cell->has_pan || (is_first_tick && setup_has_pan[c]);
                    has_expression = cell->has_expression || (is_first_tick && setup_has_expression[c]);

                    if (SRA1_REFRESH_PATCH_PER_BAR && !has_patch &&
                        sra1_push_patch_fill(&chans[c], bar_tick, (uint8_t)c, &cell->state)) {
                        free(cells); return SMF_ERR_MEMORY;
                    }
                    if (SRA1_RESET_PITCH_BEND_PER_BAR && !has_pb &&
                        sra1_push_pb_reset(&chans[c], bar_tick, (uint8_t)c)) {
                        free(cells); return SMF_ERR_MEMORY;
                    }
                    if (SRA1_RESET_MODULATION_PER_BAR && !has_mod &&
                        sra1_push_mod_reset(&chans[c], bar_tick, (uint8_t)c)) {
                        free(cells); return SMF_ERR_MEMORY;
                    }
                    if (SRA1_REFRESH_VOLUME_PER_BAR && !has_volume &&
                        sra1_push_volume_fill(&chans[c], bar_tick, (uint8_t)c, &cell->state)) {
                        free(cells); return SMF_ERR_MEMORY;
                    }
                    if (SRA1_REFRESH_PAN_PER_BAR && !has_pan &&
                        sra1_push_pan_fill(&chans[c], bar_tick, (uint8_t)c, &cell->state)) {
                        free(cells); return SMF_ERR_MEMORY;
                    }
                    if (SRA1_REFRESH_EXPRESSION_PER_BAR && !has_expression &&
                        sra1_push_expression_fill(&chans[c], bar_tick, (uint8_t)c, &cell->state)) {
                        free(cells); return SMF_ERR_MEMORY;
                    }
                    if (SRA1_INCLUDE_GCV_PER_BAR) {
                        uint8_t gcv_val = (uint8_t)MIDI_CC_SRA_GCV_OFF;
                        uint8_t ntr_val = (uint8_t)MIDI_CC_SRA_NTR_TRANS;
                        uint8_t hk_val  = (uint8_t)MIDI_CC_SRA_HIGHKEY_DEFAULT;
                        uint8_t src_ch = casm_src_for_output[c];
                        if (src_ch != 0xFF) {
                            const sty_casm_entry_t *e = &sty->casm[idx][src_ch];
                            if (e->present) {
                                gcv_val = sty_gcv_for_rtr(e->range_mid.rtr);
                                ntr_val = (e->range_mid.ntr == 2)
                                        ? (uint8_t)MIDI_CC_SRA_NTR_GUITAR
                                        : (e->range_mid.ntr == 1)
                                        ? (uint8_t)MIDI_CC_SRA_NTR_FIXED
                                        : (uint8_t)MIDI_CC_SRA_NTR_TRANS;
                                hk_val  = (e->range_mid.high_key < 12)
                                        ? e->range_mid.high_key
                                        : (uint8_t)MIDI_CC_SRA_HIGHKEY_DEFAULT;
                            }
                        }
                        if (sra1_push_sra_cc(&chans[c], bar_tick, (uint8_t)c,
                                             (uint8_t)MIDI_CC_SRA_GCV, gcv_val) ||
                            sra1_push_sra_cc(&chans[c], bar_tick, (uint8_t)c,
                                             (uint8_t)MIDI_CC_SRA_NTR, ntr_val) ||
                            sra1_push_sra_cc(&chans[c], bar_tick, (uint8_t)c,
                                             (uint8_t)MIDI_CC_SRA_HIGHKEY, hk_val)) {
                            free(cells); return SMF_ERR_MEMORY;
                        }
                    }
                }

                /* close_at_end only on this rep's own last bar: an
                   intermediate bar boundary within one rep is purely an
                   artificial chunk point (see sty_emit_order_filled()'s
                   own comment on why this is split per-bar at all) - a
                   note legitimately sustaining from one bar into the
                   next must not be force-closed there. The last bar of
                   a rep, though, really is this segment/repeat's own
                   end: the NEXT rep's first bar (if any) rewinds
                   bar_src_start back to r->start_tick again, so nothing
                   can legitimately continue past here - same boundary
                   stl.c's own per-segment clip applies at. */
                {
                    uint16_t bar_mv_mask = 0;
                    for (c = 0; c < 16; c++) {
                        if (cells[c * num_bars + b].state.bank_msb == 8)
                            bar_mv_mask |= (uint16_t)(1u << c);
                    }
                    if (copy_range(src, bar_src_start, bar_src_end, bar_tick, remap, canonical,
                                   CONVERT_MANUAL_CHANNEL_EVENTS, !CONVERT_SUB_RHYTHM_EVENTS,
                                   chans, meta_track, meta_prev_tick,
                                   sty->casm[idx], target_chord,
                                   (idx >= STY_SEC_FILL_AA && idx <= STY_SEC_FILL_BA),
                                   note_open, b == num_bars - 1, bar_mv_mask)) {
                        free(cells);
                        return SMF_ERR_MEMORY;
                    }
                }
            }
        }
        free(cells);
        *current_tick += target_ticks;
    }
    return SMF_OK;
}

/* The 18-segment "SRA 節奏格式" skeleton's own section + "is this a Main
   slot" flag, in the fixed order stl_sra1_write_metadata()'s identical
   table uses - see sty_sra1_write_metadata() below. */
typedef struct {
    sty_section_t sec;
    int is_main;
} sty_sra1_slot_t;

static const sty_sra1_slot_t STY_SRA1_SLOTS[18] = {
    { STY_SEC_INTRO_A,  0 }, /* IntroA  */
    { STY_SEC_MAIN_A,   1 }, /* MainA   */
    { STY_SEC_FILL_AA,  0 }, /* FillInA */
    { STY_SEC_MAIN_B,   1 }, /* MainB   */
    { STY_SEC_FILL_BB,  0 }, /* FillInB */
    { STY_SEC_ENDING_A, 0 }, /* EndingA */
    { STY_SEC_INTRO_B,  0 }, /* IntroB  */
    { STY_SEC_MAIN_C,   1 }, /* MainC   */
    { STY_SEC_FILL_CC,  0 }, /* FillInC */
    { STY_SEC_MAIN_D,   1 }, /* MainD   */
    { STY_SEC_FILL_DD,  0 }, /* FillInD */
    { STY_SEC_ENDING_B, 0 }, /* EndingB */
    { STY_SEC_INTRO_C,  0 }, /* IntroC  */
    { STY_SEC_ENDING_C, 0 }, /* EndingC */
    { STY_SEC_INTRO_D,  0 }, /* IntroD  */
    { STY_SEC_ENDING_D, 0 }, /* EndingD */
    { STY_SEC_FILL_AB,  0 }, /* FillInE */
    { STY_SEC_FILL_BA,  0 }  /* Break   */
};

/* Human-readable names for STY_SRA1_SLOTS' own 18 entries, same fixed
   order - see sty_sra1_write_metadata()'s own comment for why a second,
   plain-text rendering of the same 18 values is also written alongside
   the FF 7F binary one (mirrors stl.c's identical STL_SRA1_SLOT_NAMES). */
static const char *const STY_SRA1_SLOT_NAMES[18] = {
    "IntroA", "MainA", "FillInA", "MainB", "FillInB", "EndingA",
    "IntroB", "MainC", "FillInC", "MainD", "FillInD", "EndingB",
    "IntroC", "EndingC", "IntroD", "EndingD", "FillInE", "Break"
};

static uint16_t sty_sra1_slot_bars(const sty_file_t *sty, const sty_sra1_slot_t *slot,
                                    uint32_t main_lcm, uint32_t ticks_per_bar) {
    const sty_section_range_t *r = &sty->sections[slot->sec];
    if (!r->present || r->end_tick <= r->start_tick) return 0;
    if (slot->is_main && main_lcm > 0) return (uint16_t)(main_lcm / ticks_per_bar);
    return (uint16_t)((r->end_tick - r->start_tick) / ticks_per_bar);
}

/* Builds and appends the metadata block stl.c's stl_sra1_write_metadata()
   documents in full - see this function's own caller's doc comment for
   the .STY-specific notes. Returns 0 on success. */
static int sty_sra1_write_metadata(const sty_file_t *sty, smf_track_t *meta_track,
                                    uint32_t main_lcm, uint32_t ticks_per_bar) {
    uint8_t payload[3 + 21 * 2];
    uint32_t usec_per_qn;
    int bpm, beat_note_value, beats_per_bar, i;

    usec_per_qn = sty->has_tempo
        ? (((uint32_t)sty->tempo_data[0] << 16) | ((uint32_t)sty->tempo_data[1] << 8) | sty->tempo_data[2])
        : 0;
    bpm = usec_per_qn ? (int)(60000000u / usec_per_qn) : 0;
    beat_note_value = 1 << (sty->has_timesig ? sty->timesig_data[1] : 2);
    beats_per_bar = sty->has_timesig ? sty->timesig_data[0] : 4;

    payload[0] = 'S'; payload[1] = 'R'; payload[2] = 'A';
    payload[3] = (uint8_t)((unsigned)bpm >> 8);             payload[4] = (uint8_t)bpm;
    payload[5] = (uint8_t)((unsigned)beat_note_value >> 8); payload[6] = (uint8_t)beat_note_value;
    payload[7] = (uint8_t)((unsigned)beats_per_bar >> 8);   payload[8] = (uint8_t)beats_per_bar;
    for (i = 0; i < 18; i++) {
        uint16_t bars = sty_sra1_slot_bars(sty, &STY_SRA1_SLOTS[i], main_lcm, ticks_per_bar);
        payload[9 + i * 2]     = (uint8_t)(bars >> 8);
        payload[9 + i * 2 + 1] = (uint8_t)bars;
    }
    if (smf_track_add_meta(meta_track, 0, SMF_META_SEQUENCER_SPECIFIC,
                            payload, (uint32_t)sizeof(payload)) != SMF_OK) {
        return -1;
    }

    /* User-requested (see stl.c's identical STL_SRA1_SLOT_NAMES/Text
       event comment for the full rationale): mainstream DAWs show no
       way to inspect a raw FF 7F Sequencer-Specific event's payload, so
       this also writes the exact same 18 values as a human-readable
       Text meta-event (FF 01), at the same tick (0), right after the
       binary event above - purely for manual inspection; nothing in
       this codebase ever reads it back. */
    {
        char text[512];
        int len = snprintf(text, sizeof(text), "SRA tempo=%dbpm note=%d beats=%d",
                            bpm, beat_note_value, beats_per_bar);
        for (i = 0; i < 18 && len > 0 && (size_t)len < sizeof(text); i++) {
            uint16_t bars = sty_sra1_slot_bars(sty, &STY_SRA1_SLOTS[i], main_lcm, ticks_per_bar);
            len += snprintf(text + len, sizeof(text) - (size_t)len, " %s=%u",
                             STY_SRA1_SLOT_NAMES[i], (unsigned)bars);
        }
        if (len > 0 && (size_t)len < sizeof(text)) {
            if (smf_track_add_meta(meta_track, 0, SMF_META_TEXT,
                                    (const uint8_t *)text, (uint32_t)len) != SMF_OK) {
                return -1;
            }
        }
    }
    return 0;
}

/* "SRA 節奏格式" stage 1 for .STY: builds on stage 0 (sty_to_smf_sra(),
   itself untouched by this function) in three ways (the metadata block
   below, then the two described further down):
   - writes the same user-requested metadata block stl.c's
     stl_sra1_write_metadata() does (see its own long comment for the
     full rationale/layout - same Sequencer-Specific/FF 7F event, same
     ASCII "SRA" tag, same 21 big-endian 16-bit values in the same
     order) - here, the 18-segment bar counts come from
     sty_section_range_t's own start_tick/end_tick (a .STY section's
     length IS its real tick span - see sty_main_lcm()'s comment) divided
     by ticks_per_bar, with Main A/B/C/D using main_lcm/ticks_per_bar
     instead whenever present (the .STY analogue of .STL's "folded to
     the global LCM" rule). Placed at tick 0, alongside sty_build_header()'s
     own Tempo/Time Signature (untouched by PAD_LEADING_BLANK_BAR, same
     reasoning as that macro's own comment) - entirely outside
     sty_emit_order_filled()'s per-bar fill mechanisms (those only ever
     touch MIDI channel-voice messages via chan_push(), never a meta
     event on meta_track).
   - copies the single-chord SRA walkthrough three times, labeled
     " (Major)"/" (minor)"/" (7th)" (matching stl_chord_name()'s exact
     text), so the output's shape lines up with .STL's native x3-chord
     walkthrough. This does NOT claim .STY files actually have 3
     chord-specific variants the way .STL does (they don't - a style is
     authored once, in one source chord, and harmonized live via CASM;
     see sty.h) - the three
     copies are byte-for-byte identical content under three different
     labels, purely so the two formats' --sra output can be compared
     side by side. By design, this x3
     repetition is done GROUP BY GROUP (STY_SRA1_GROUPS, one of the
     18-slot skeleton's 6 groups - IntroA..EndingA / IntroB..EndingB /
     IntroC-EndingC / IntroD-EndingD / FillInAB / FillInBA), each
     group's own x3-chord copies completing before the next group
     starts - NOT "all 18 slots once per chord, chord outermost of
     everything" (an earlier version of this function did exactly that,
     a single sty_emit_order_filled() call over the whole STY_ORDER_SRA
     array repeated 3 times) - matching how .STL's own
     emit_container_segments_sra1() has always nested its own chord
     loop WITHIN each of its 6 groups (container 1's Basic/Advanced
     axes, container 2's Intro/Ending/Fill groups), never around the
     whole 18-slot walkthrough.
   - within each of those three copies, expands Main A/B/C/D to their
     LCM (each looped as a whole) via sty_emit_order_filled() - the .STY
     analogue of .STL stage 1's Main-LCM rule. .STY has
     no analogue of .STL stage 1's OTHER rule (per-part blank-measure
     filling - a .STY section has no per-channel declared length separate
     from its own tick span, so there's nothing to fill within one), and
     needs no validation/rejection step either - see sty_main_lcm()'s
     doc comment for why.
   Returns NULL on error (check *out_status). */
smf_t *sty_to_smf_sra1(const sty_file_t *sty, smf_status_t *out_status) {
    static const char *const CHORD_LABELS[3] = { " (Major)", " (minor)", " (7th)" };
    smf_status_t status = SMF_OK;
    smf_t *out = NULL;
    smf_track_t *meta_track = NULL;
    chan_events_t chans[16];
    uint32_t setup_count[16];
    sra1_patch_t setup_state[16];
    int setup_has_patch[16], setup_has_pb[16], setup_has_mod[16];
    int setup_has_volume[16], setup_has_pan[16], setup_has_expression[16];
    uint32_t ticks_per_bar;
    uint32_t meta_prev_tick = 0, current_tick = 0, main_lcm;
    int ch, i;

    if (!sty || !sty->midi || sty->midi->ntrks == 0) { status = SMF_ERR_ARG; goto done; }
    memset(chans, 0, sizeof(chans));

    main_lcm = sty_main_lcm(sty);

    out = sty_build_header(sty, &status, &meta_track, chans, setup_count, STY_SRA1_FINAL_CHANNEL,
                            CONVERT_MANUAL_CHANNEL_EVENTS, main_lcm, &current_tick, &meta_prev_tick);
    if (!out) goto done;
    /* Discards sty_build_header()'s own setup_end_tick starting point -
       see that function's own comment for why --sra 1/2 is the one
       caller that does this, replacing it with PAD_LEADING_BLANK_BAR's
       fixed one-bar lead-in instead. */
    current_tick = 0;
    if (PAD_LEADING_BLANK_BAR) current_tick += sty_ticks_per_bar(sty);

    /* setup_state[]: the fixed per-channel patch state the Setup block
       itself establishes - what replay_setup() re-asserts at the start
       of EVERY section (see sra1_compute_bar_cells()'s comment for why
       every section's fill logic restarts from this same fixed state
       rather than carrying anything across sections). */
    for (ch = 0; ch < 16; ch++) {
        uint32_t k;
        setup_state[ch].program = -1;
        setup_state[ch].bank_msb = -1;
        setup_state[ch].bank_lsb = -1;
        setup_state[ch].volume = 100; /* GM default - see SRA1_REFRESH_VOLUME_PER_BAR's comment */
        setup_state[ch].pan = 64;     /* GM default (center) - see SRA1_REFRESH_PAN_PER_BAR's comment */
        setup_state[ch].expression = 127; /* GM default (wide open) - see SRA1_REFRESH_EXPRESSION_PER_BAR's comment */
        setup_has_patch[ch] = 0;
        setup_has_pb[ch] = 0;
        setup_has_mod[ch] = 0;
        setup_has_volume[ch] = 0;
        setup_has_pan[ch] = 0;
        setup_has_expression[ch] = 0;
        for (k = 0; k < setup_count[ch]; k++) {
            const out_evt_t *e = &chans[ch].events[k];
            uint8_t hi = (uint8_t)(e->status & 0xF0);
            if (hi == 0xC0) { setup_state[ch].program = e->data1; setup_has_patch[ch] = 1; }
            else if (hi == 0xB0 && e->data1 == MIDI_CC_BANK_SELECT_MSB) {
                setup_state[ch].bank_msb = e->data2; setup_has_patch[ch] = 1;
            } else if (hi == 0xB0 && e->data1 == MIDI_CC_BANK_SELECT_LSB) {
                setup_state[ch].bank_lsb = e->data2; setup_has_patch[ch] = 1;
            } else if (hi == 0xB0 && e->data1 == MIDI_CC_MODULATION) {
                setup_has_mod[ch] = 1;
            } else if (hi == 0xB0 && e->data1 == MIDI_CC_VOLUME) {
                setup_state[ch].volume = e->data2; setup_has_volume[ch] = 1;
            } else if (hi == 0xB0 && e->data1 == MIDI_CC_PAN) {
                setup_state[ch].pan = e->data2; setup_has_pan[ch] = 1;
            } else if (hi == 0xB0 && e->data1 == MIDI_CC_EXPRESSION) {
                setup_state[ch].expression = e->data2; setup_has_expression[ch] = 1;
            } else if (hi == 0xE0) {
                setup_has_pb[ch] = 1;
            }
        }
    }
    ticks_per_bar = sty_ticks_per_bar(sty);

    /* Groups outer, chord inner: each of the 18-slot skeleton's 6 groups
       (STY_SRA1_GROUPS) completes its own full x3-chord repetition
       before the next group starts - see STY_SRA1_GROUPS' own comment
       for why this grouping (not "all 18 slots once per chord") is the
       one that matches .STL's own emit_container_segments_sra1(). */
    {
        int g;
        for (g = 0; g < 6; g++) {
            for (i = 0; i < 3; i++) {
                /* (sty_filter_chord_t)i relies on CHORD_LABELS' own order
                   (Major/minor/7th) matching sty_filter_chord_t's enum
                   order exactly - both are this same function's own
                   local/static arrays, not expected to drift apart. */
                status = sty_emit_order_filled(sty, STY_SRA1_GROUPS[g].order, STY_SRA1_GROUPS[g].count,
                                                CHORD_LABELS[i], (sty_filter_chord_t)i, main_lcm,
                                                STY_SRA1_FINAL_CHANNEL, meta_track,
                                                chans, setup_count, setup_state, ticks_per_bar,
                                                setup_has_patch, setup_has_pb, setup_has_mod,
                                                setup_has_volume, setup_has_pan, setup_has_expression,
                                                &current_tick, &meta_prev_tick);
                if (status != SMF_OK) goto done;
            }
        }
    }

    if (meta_track) {
        status = smf_track_add_end_of_track(meta_track,
                                            current_tick > meta_prev_tick ? current_tick - meta_prev_tick : 0);
        if (status != SMF_OK) goto done;
    }

    status = sty_finish_tracks(sty, out, chans, STY_SRA1_NAME_SOURCE);

done:
    for (ch = 0; ch < 16; ch++) free(chans[ch].events);
    if (status != SMF_OK && out) { smf_free(out); out = NULL; }
    if (out_status) *out_status = status;
    return out;
}

/* ------------------------------------------------------------------ */
/* GCV report (sty2mid --gcv)                                           */
/* ------------------------------------------------------------------ */

/* Display width of a UTF-8 string - see stl.c's identical helper for
   the reasoning (including why the report text is literal UTF-8 rather
   than hex escapes).  Each converter keeps its own copy, by design. */
static size_t gcv_disp_width(const char *s) {
    size_t w = 0;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        unsigned long cp;
        int n, k;
        if (c < 0x80)                { cp = c;          n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1Fu;  n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0Fu;  n = 3; }
        else                         { cp = c & 0x07u;  n = 4; }
        for (k = 1; k < n && s[k]; k++)
            cp = (cp << 6) | (unsigned long)((unsigned char)s[k] & 0x3F);
        w += ((cp >= 0x1100 && cp <= 0x115F) ||
              (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F) ||
              (cp >= 0xAC00 && cp <= 0xD7A3) ||
              (cp >= 0xF900 && cp <= 0xFAFF) ||
              (cp >= 0xFE30 && cp <= 0xFE6F) ||
              (cp >= 0xFF00 && cp <= 0xFF60) ||
              (cp >= 0xFFE0 && cp <= 0xFFE6)) ? 2u : 1u;
        s += n;
    }
    return w;
}

static void gcv_pad(FILE *f, const char *s, size_t width) {
    size_t w = gcv_disp_width(s);
    fputs(s, f);
    while (w < width) { fputc(' ', f); w++; }
}

static void gcv_rule(FILE *f, char ch, int n) {
    while (n-- > 0) fputc(ch, f);
    fputc('\n', f);
}

static const char *gcv_root_name(uint8_t root) {
    static const char *const ROOTS[12] = {
        "C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B"
    };
    return (root < 12) ? ROOTS[root] : "?";
}

static const char *gcv_chord_name(uint8_t c) {
    static const char *const CHORDS[35] = {
        "Maj",      "Maj6",     "Maj7",     "Maj7#11",  "Maj(9)",
        "Maj7(9)",  "Maj6(9)",  "aug",      "min",      "min6",
        "min7",     "min7b5",   "min(9)",   "min7(9)",  "min7(11)",
        "minMaj7",  "minMaj7(9)","dim",     "dim7",     "7th",
        "7sus4",    "7b5",      "7(9)",     "7#11",     "7(13)",
        "7(b9)",    "7(b13)",   "7(#9)",    "Maj7aug",  "7aug",
        "1+8",      "1+5",      "sus4",     "1+2+5",    "cancel"
    };
    return (c < 35) ? CHORDS[c] : "?";
}

static const char *gcv_rtr_meaning(unsigned rtr) {
    switch (rtr) {
        case 0: return "Stop";
        case 1: return "Pitch shift";
        case 2: return "Pitch shift to root";
        case 3: return "Retrigger";
        case 4: return "Retrigger to root";
        default: return "(未定義)";
    }
}

sty_status_t sty_write_gcv_report(const sty_file_t *sty,
                                   const char *source_name,
                                   const char *mid_name,
                                   const char *out_path) {
    /* Same output channels the engine calls ACC1-ACC6 - see
       STY_SRA1_FINAL_CHANNEL above for how a source channel reaches
       them. */
    static const uint8_t ACC_CH[6] = { 4, 5, 6, 7, 11, 12 };
    int raw_notes[STY_SEC_COUNT][16];
    FILE *f;
    size_t pi;

    if (!sty || !out_path) return STY_ERR_ARG;
    if (!(f = fopen(out_path, "wb"))) return STY_ERR_IO;

    memset(raw_notes, 0, sizeof(raw_notes));
    if (sty->midi && sty->midi->ntrks > 0) {
        const smf_track_t *tr = sty->midi->tracks[0];
        uint32_t abs_t = 0, ti;
        for (ti = 0; ti < tr->count; ti++) {
            const smf_event_t *ev = &tr->events[ti];
            abs_t += ev->delta_time;
            if (ev->kind != SMF_EVENT_MIDI ||
                (ev->status & 0xF0) != 0x90 || ev->data[1] == 0) continue;
            {
                int ch = ev->status & 0x0F;
                int sidx;
                for (sidx = 0; sidx < STY_SEC_COUNT; sidx++) {
                    const sty_section_range_t *sr = &sty->sections[sidx];
                    if (sr->present && abs_t >= sr->start_tick && abs_t < sr->end_tick) {
                        uint8_t canon = (uint8_t)(sty->channel_remap[sidx][ch] & 0x0F);
                        uint8_t fin = (uint8_t)(STY_SRA1_FINAL_CHANNEL[canon] & 0x0F);
                        raw_notes[sidx][fin]++;
                        break;
                    }
                }
            }
        }
    }

    fputs("SRA GCV 明細 — 含完整原始來源值\n", f);
    gcv_rule(f, '=', 88);
    fprintf(f, "風格     : %s\n", sty->style_name);
    if (source_name) fprintf(f, "來源     : %s\n", source_name);
    if (mid_name)    fprintf(f, "轉換結果 : %s\n", mid_name);
    fprintf(f, "格式     : Yamaha .STY / .PRS (%s)\n\n", sty->is_sff2 ? "SFF2" : "SFF1");
    fputs("GCV 來源值 : CASM Ctab/Ctb2 的 mid range 欄位（完整未處理）。\n", f);
    fputs("             RTR 決定 GCV：\n", f);
    fputs("                 rtr == 0x01/0x02 (Pitch shift)   -> Hold (CC110=64)\n", f);
    fputs("                 rtr == 0x03/0x04 (Retrigger)     -> Retrig (CC110=127)\n", f);
    fputs("                 其他 (0x00 Stop 或無 CASM)      -> Off (CC110=0)\n", f);
    fputs("             Root / Chord 為來源和弦根音與類型；Mute 為 Maj/min/7th 啟用狀態\n", f);
    fputs("             (M/m/7 表示有聲，'-' 表示該和弦下靜音)。\n", f);
    fputs("             src 欄是 CASM 的來源 channel；輸出 channel 由 CASM 的\n", f);
    fputs("             channel_remap 再與 SRA 的固定對應表合成而得。\n", f);
    fputs("GCV On     = 引擎視該 channel 為 sustained tones（持續型音色）。"
          "僅 format B 生效。\n\n", f);

    fputs("逐區段明細\n", f);
    gcv_rule(f, '-', 93);
    gcv_pad(f, "部位", 7);   gcv_pad(f, "ch", 5);    gcv_pad(f, "style part", 19);
    gcv_pad(f, "src", 5);    gcv_pad(f, "Root", 6);  gcv_pad(f, "Chord", 11);
    gcv_pad(f, "Mute", 6);   gcv_pad(f, "NTR", 6);   gcv_pad(f, "NTT", 6);
    gcv_pad(f, "HKey", 6);   gcv_pad(f, "RTR", 6);   gcv_pad(f, "GCV", 5);
    fputs("RTR 意義\n", f);

    for (pi = 0; pi < 6; pi++) {
        uint8_t outch = ACC_CH[pi];
        char pname[8], buf[32];
        int idx, seen = 0;

        snprintf(pname, sizeof(pname), "ACC%d", (int)(pi + 1));

        /* A part with no CASM entry in ANY style part has no content at
           all on this output channel; collapse it to one line rather
           than repeating "no CASM entry" for every style part. */
        {
            int any = 0;
            for (idx = 0; idx < STY_SEC_COUNT && !any; idx++) {
                const sty_section_range_t *r = &sty->sections[idx];
                int c;
                if (!r->present || r->end_tick <= r->start_tick) continue;
                if (raw_notes[idx][outch] > 0) { any = 1; break; }
                for (c = 0; c < 16; c++) {
                    uint8_t canon = (uint8_t)(sty->channel_remap[idx][c] & 0x0F);
                    if ((STY_SRA1_FINAL_CHANNEL[canon] & 0x0F) == outch &&
                        sty->casm[idx][c].present) { any = 1; break; }
                }
            }
            if (!any) {
                gcv_pad(f, pname, 7);
                snprintf(buf, sizeof(buf), "%u", (unsigned)outch); gcv_pad(f, buf, 5);
                fputs("—  此部位在本風格中沒有任何內容\n", f);
                continue;
            }
        }

        for (idx = 0; idx < STY_SEC_COUNT; idx++) {
            const sty_section_range_t *r = &sty->sections[idx];
            const sty_casm_entry_t *e = NULL;
            int c, src = -1, on = 0;

            if (!r->present || r->end_tick <= r->start_tick) continue;

            /* Reverse the composed source -> output remap, exactly as
               sty_emit_order_filled() does - including its "last match
               wins" behaviour: it fills casm_src_for_output[] with an
               ascending loop, so a later source channel mapping to the
               same output overwrites an earlier one.  Breaking on the
               FIRST match here would pick a different CASM entry than
               the emitter actually used. */
            for (c = 0; c < 16; c++) {
                uint8_t canon = (uint8_t)(sty->channel_remap[idx][c] & 0x0F);
                if ((STY_SRA1_FINAL_CHANNEL[canon] & 0x0F) == outch) src = c;
            }
            if (src >= 0) e = &sty->casm[idx][src];
            if (e && e->present) {
                uint8_t gv = sty_gcv_for_rtr(e->range_mid.rtr);
                on = (gv == (uint8_t)MIDI_CC_SRA_GCV_HOLD) ? 1 :
                     (gv == (uint8_t)MIDI_CC_SRA_GCV_ON)   ? 2 : 0;
            }

            seen++;
            gcv_pad(f, pname, 7);
            snprintf(buf, sizeof(buf), "%u", (unsigned)outch); gcv_pad(f, buf, 5);
            gcv_pad(f, sty_section_name((sty_section_t)idx), 19);
            if (!e || !e->present) {
                int rnotes = raw_notes[idx][outch];
                gcv_pad(f, "-", 5);
                gcv_pad(f, "--", 6); gcv_pad(f, "--", 11); gcv_pad(f, "---", 6);
                gcv_pad(f, "--", 6); gcv_pad(f, "--", 6);  gcv_pad(f, "--", 6);
                gcv_pad(f, "--", 6); gcv_pad(f, "Off", 5);
                if (rnotes > 0) {
                    int is_mf = (idx >= STY_SEC_FILL_AA && idx <= STY_SEC_FILL_BA);
                    fprintf(f, "（無 CASM 對應；原軌 %d 音%s）\n",
                            rnotes, is_mf ? "已靜音" : "原音放行");
                } else {
                    fputs("（無 CASM 對應；無音符）\n", f);
                }
                continue;
            }
            {
                char mute_s[4];
                mute_s[0] = sty_filter_chord_audible(e, STY_FILTER_CHORD_MAJOR) ? 'M' : '-';
                mute_s[1] = sty_filter_chord_audible(e, STY_FILTER_CHORD_MINOR) ? 'm' : '-';
                mute_s[2] = sty_filter_chord_audible(e, STY_FILTER_CHORD_7TH)   ? '7' : '-';
                mute_s[3] = '\0';
                snprintf(buf, sizeof(buf), "%d", src);                     gcv_pad(f, buf, 5);
                gcv_pad(f, gcv_root_name(e->source_root), 6);
                gcv_pad(f, gcv_chord_name(e->source_chord_type), 11);
                gcv_pad(f, mute_s, 6);
                snprintf(buf, sizeof(buf), "%02X", e->range_mid.ntr);      gcv_pad(f, buf, 6);
                snprintf(buf, sizeof(buf), "%02X", e->range_mid.ntt);      gcv_pad(f, buf, 6);
                gcv_pad(f, gcv_root_name(e->range_mid.high_key), 6);
                snprintf(buf, sizeof(buf), "%02X", e->range_mid.rtr);      gcv_pad(f, buf, 6);
                gcv_pad(f, (on == 1) ? "Hold" : (on == 2) ? "Retr" : "Off", 5);
                fprintf(f, "%s\n", gcv_rtr_meaning(e->range_mid.rtr));
            }
        }
        if (seen == 0) {
            gcv_pad(f, pname, 7);
            snprintf(buf, sizeof(buf), "%u", (unsigned)outch); gcv_pad(f, buf, 5);
            fputs("—  此部位在本風格中沒有任何內容\n", f);
        }
    }

    fputs("\n彙總（逐部位的 style part 數）\n", f);
    gcv_rule(f, '-', 78);
    gcv_pad(f, "部位", 7); gcv_pad(f, "ch", 5);
    gcv_pad(f, "GCV On", 10); gcv_pad(f, "GCV Off", 10);
    fputs("結論\n", f);
    for (pi = 0; pi < 6; pi++) {
        uint8_t outch = ACC_CH[pi];
        char pname[8], buf[16];
        int idx, on = 0, off = 0;

        snprintf(pname, sizeof(pname), "ACC%d", (int)(pi + 1));
        for (idx = 0; idx < STY_SEC_COUNT; idx++) {
            const sty_section_range_t *r = &sty->sections[idx];
            int c, src = -1;
            if (!r->present || r->end_tick <= r->start_tick) continue;
            for (c = 0; c < 16; c++) {
                uint8_t canon = (uint8_t)(sty->channel_remap[idx][c] & 0x0F);
                if ((STY_SRA1_FINAL_CHANNEL[canon] & 0x0F) == outch) src = c;
            }
            if (src >= 0 && sty->casm[idx][src].present &&
                sty_gcv_for_rtr(sty->casm[idx][src].range_mid.rtr) !=
                    (uint8_t)MIDI_CC_SRA_GCV_OFF) on++;
            else off++;
        }
        gcv_pad(f, pname, 7);
        snprintf(buf, sizeof(buf), "%u", (unsigned)outch); gcv_pad(f, buf, 5);
        if (on == 0 && off > 0) {
            /* Same "no CASM entry anywhere" case as above. */
            int any = 0, idx2, c2;
            for (idx2 = 0; idx2 < STY_SEC_COUNT && !any; idx2++) {
                const sty_section_range_t *r2 = &sty->sections[idx2];
                if (!r2->present || r2->end_tick <= r2->start_tick) continue;
                for (c2 = 0; c2 < 16; c2++) {
                    uint8_t canon = (uint8_t)(sty->channel_remap[idx2][c2] & 0x0F);
                    if ((STY_SRA1_FINAL_CHANNEL[canon] & 0x0F) == outch &&
                        sty->casm[idx2][c2].present) { any = 1; break; }
                }
            }
            if (!any) off = 0;
        }
        if (on + off == 0) {
            gcv_pad(f, "-", 10); gcv_pad(f, "-", 10);
            fputs("此部位無內容\n", f);
            continue;
        }
        snprintf(buf, sizeof(buf), "%d", on);  gcv_pad(f, buf, 10);
        snprintf(buf, sizeof(buf), "%d", off); gcv_pad(f, buf, 10);
        fputs(on && !off ? "全部 On\n" : (off && !on ? "全部 Off\n" : "逐區段不同\n"), f);
    }

    fputs("\n註：SRA 引擎會完整載入全部 18 區段（預設優先使用第 2 組 IntroB / MainC /\n", f);
    fputs("    FillInC / MainD / FillInD / EndingB，並可即時切換至其他區段）。若上表為\n", f);
    fputs("    「逐區段不同」，實際播放時的行為取決於當下正在播放區段各自的 GCV，\n", f);
    fputs("    不是整個檔案的多數決。\n", f);

    if (ferror(f)) { fclose(f); return STY_ERR_IO; }
    return fclose(f) == 0 ? STY_OK : STY_ERR_IO;
}
