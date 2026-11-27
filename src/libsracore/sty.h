/*
 * sty.h - reader for Yamaha-style ".sty"/".prs" auto-accompaniment style
 * files, and a converter to the smf_t model from smf.h so a parsed style
 * can be written out as a standard .mid file.
 *
 * UNLIKE stl.h (a from-scratch reverse-engineered format), this format
 * is covered by a well-documented community specification. Nothing here
 * was reverse-engineered by hex analysis; every field below is taken
 * from that description.
 *
 * ------------------------------------------------------------------
 * File layout:
 *
 * A style file is a standard SMF format-0 file (the "MIDI section") -
 * MThd + exactly one MTrk chunk, using ordinary delta-time / running-
 * status / meta-event encoding, no different from any other SMF -
 * followed by zero or more self-describing extension chunks, each shaped
 * exactly like a generic SMF "alien chunk" (4-byte ASCII id, 4-byte big-
 * endian length, that many data bytes): CASM (channel-to-part mapping,
 * mute/transposition rules), OTSc (One Touch Setting presets, themselves
 * containing 1-4 more standard MIDI tracks), FNRc (Music Finder database,
 * unrelated to musical content), MHhd (very rare, purpose unknown even to
 * the spec's own authors). Because all of these share the ordinary SMF
 * chunk shape, smf_load_memory() (see smf.h) already parses the MIDI
 * section correctly and silently skips the rest as alien chunks, per the
 * SMF spec itself ("expect alien chunks and treat them as if they
 * weren't there") - this library calls smf_load_memory() directly on the
 * whole .sty/.prs file rather than re-implementing MIDI parsing; it never
 * needed to invent its own record format the way stl.c did.
 *
 * Inside the MIDI section, the musical content for each style part
 * (Intro A, Main A, Fill In AA, Ending A, ...) is NOT separated into its
 * own track or address slot the way stl.h's format is: it is one single
 * MIDI track (format 0), where a Marker meta-event (text = the style
 * part's name, e.g. "Main A") is inserted at the first tick of that
 * part's data; the part runs from there up to the next marker (of any
 * kind - the spec permits style parts in any order, so "next marker" is
 * the only reliable end boundary, not a fixed table). The very first
 * measure instead carries two SETUP markers - "SFF1"/"SFF2" (format
 * version) followed by the style name as a Track Name meta-event, then
 * "SInt" followed by Program Change / Control Change / sysex events that
 * establish each channel's default instrument, volume, pan, reverb,
 * chorus, etc. before any style part plays.
 *
 * The 8 accompaniment parts (Sub Rhythm/Rhythm/Bass/Chord1/Chord2/Pad/
 * Phrase1/Phrase2) are simply fixed MIDI channels 9-16 within that one
 * track (see sty_channel_default_name()), already recorded together as a
 * real, correctly-timed ensemble. Unlike stl.h's format, there is no
 * "how do N independently-recorded parts line up with each other"
 * problem to solve here: the source data already IS a synchronized
 * multi-channel performance, so sty_to_smf() only has to concatenate
 * whole sections onto a shared timeline, never realign anything within
 * one.
 *
 * A style is authored in one fixed "source chord" (almost always CMaj7)
 * and real instruments transpose it live to whatever chord the musician
 * is holding, using rules recorded in the CASM section (a Note
 * Transposition Rule / Note Transposition Table per source channel, plus
 * chord/note mute rules). sty_to_smf() does NOT implement any of this
 * live-transposition/mute logic - by explicit scope decision, not because
 * it's unknown (the spec documents it in detail): it plays back exactly
 * what's recorded, in the original/source chord, once per style part, in
 * a fixed canonical order (see sty_section_t) - analogous to stl_to_smf()
 * but without the loop-repetition question that format required, since a
 * style part here is played back exactly once regardless of what real
 * hardware would do with it (Main sections normally repeat indefinitely
 * until the player changes section; that decision is deliberately left
 * out of this converter's scope).
 *
 * From CASM (if present), the per-source-channel 8-character Name field
 * (Table 12 byte[1..8], identical layout in both the older "Ctab" and
 * newer "Ctb2" sub-structure) is read, purely to label output tracks with
 * the style author's own channel names - if CASM is absent, or a channel
 * isn't described in it, the fixed default part name for that channel
 * (Table 32) is used instead.
 *
 * CASM's transposition-rule and mute fields (Source Root/Chord Type,
 * Chord Mute, NTR, NTT, Note Low/High Limit - see sty_casm_entry_t) are
 * also READ and stored, per (style part, source channel), the same
 * scoping channel_remap already uses. Real files use the newer "Ctb2"
 * sub-structure; the older "Ctab" layout's byte offsets are taken from
 * the specification and are untested.
 * Reading this data is NOT the same as interpreting it: sty_to_smf()
 * still does not implement any live transposition/mute logic - by the
 * same explicit scope decision as before - it plays back exactly what's
 * recorded, in the original/source chord, once per style part. Whether
 * and how to use this now-available data for anything beyond that is a
 * separate, not-yet-made decision.
 *
 * Confidence: everything above comes from a well-documented community
 * specification rather than reverse engineering. That specification's
 * own authors flag a handful of unresolved edge cases - the full
 * semantics of the Cntt structure, a few unknown trailing Ctb2 bytes,
 * Chord Mute bits 2/3 - none of which this library reads.
 */
#ifndef STY_H
#define STY_H

#include <stddef.h>
#include <stdint.h>

#include "smf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    STY_OK         = 0,
    STY_ERR_ARG    = -1,
    STY_ERR_MEMORY = -2,
    STY_ERR_IO     = -3,
    STY_ERR_FORMAT = -4
} sty_status_t;

const char *sty_strerror(sty_status_t code);

/* The style parts named in the spec (Table 28), in the fixed canonical
   order sty_to_smf() lays them out in: all Intros, then each "Fill In XX"
   immediately followed by the Main it leads into, then all Endings - see
   the per-value comments below for why the fills are interleaved with
   the Mains rather than grouped separately. A part missing from a given
   file is simply skipped, no gap left (same rule as stl_to_smf()).
   "Intro D"/"Ending D" (PSR-2000 only) and "Fill In AB" (PSR-8000 only)
   are recognized but rare. */
typedef enum {
    STY_SEC_INTRO_A = 0,
    STY_SEC_INTRO_B,
    STY_SEC_INTRO_C,
    STY_SEC_INTRO_D,
    /* Each "Fill In XX" immediately precedes the Main it fills into -
       mirroring the order Roland's own Style Converter Manual documents
       for the analogous STL format ("... FILL IN to VARIATION,
       VARIATION, FILL IN to ORIGINAL, ..." - a fill always leads
       straight into what it's named after), rather than grouping all
       fills together at the end the way an earlier version of both
       stl_to_smf() and this converter did. */
    STY_SEC_FILL_AA,
    STY_SEC_MAIN_A,
    STY_SEC_FILL_BB,
    STY_SEC_MAIN_B,
    STY_SEC_FILL_CC,
    STY_SEC_MAIN_C,
    STY_SEC_FILL_DD,
    STY_SEC_MAIN_D,
    STY_SEC_FILL_AB, /* PSR-8000 only */
    STY_SEC_FILL_BA, /* the "Break" section, per the spec's own footnote */
    STY_SEC_ENDING_A,
    STY_SEC_ENDING_B,
    STY_SEC_ENDING_C,
    STY_SEC_ENDING_D,
    STY_SEC_COUNT
} sty_section_t;

/* The exact, case-sensitive marker text for a style part (e.g. "Main A"),
   as it appears in the source file. Never returns NULL. */
const char *sty_section_name(sty_section_t sec);

/* One recognized style part found in the source file. */
typedef struct {
    int present;          /* 0 if this style part has no marker in the file */
    uint32_t start_tick;  /* absolute tick in the SOURCE midi section */
    uint32_t end_tick;    /* exclusive; the tick of the next marker (of any kind) */
} sty_section_range_t;

/* 8-character (max) channel label read from the CASM section's Ctab/Ctb2
   Name field (Table 12), trimmed of trailing spaces; empty if CASM is
   absent or doesn't describe this channel. */
typedef struct {
    char name[9];
} sty_channel_label_t;

/* One CASM Ctab/Ctb2 "second part" note-range sub-structure (Table 12's
   NTR..RTR fields for the old "Ctab" layout; one of up to 3 - low/mid/
   high - for the newer "Ctb2" layout, Table 15). Raw values, exactly as
   the specification documents them; not reinterpreted or applied by
   this library (see the file header comment's scope note). */
typedef struct {
    uint8_t ntr;              /* Note Transposition Rule: Ctab 0/1 (Root
                                  Transposition/Root Fixed); Ctb2 adds 2
                                  (Guitar) */
    uint8_t ntt;               /* Note Transposition Table - meaning
                                  depends on ntr (see the spec); Ctb2's
                                  bit 7 is a separate "Bass on/off" flag */
    uint8_t high_key;          /* 0=C .. 0x0B=B */
    uint8_t note_low_limit;    /* MIDI note number 0-127 */
    uint8_t note_high_limit;   /* MIDI note number 0-127 */
    uint8_t rtr;               /* Retrigger Rule, 0-5 */
} sty_ntt_range_t;

/* One CASM Ctab/Ctb2 structure's data for one (style part group, source
   channel) pair - everything in Table 12/13/15 this library reads beyond
   the Name/Destination-channel fields already covered by channel_label/
   channel_remap. `present` is 0 when CASM has no Ctab/Ctb2 entry for this
   (section, source channel) combination (the common case: most files
   only cover a subset of channels per Sdec grouping). */
typedef struct {
    int present;
    int is_ctb2;               /* 1 if this came from a "Ctb2" structure,
                                   0 from the older "Ctab" one (see the
                                   file header comment - Ctab support is
                                   untested) */
    uint8_t source_root;       /* Table 12 byte 18: 0=C .. 0x0B=B - the
                                   key the source channel was recorded in
                                   (together with source_chord_type) */
    uint8_t source_chord_type; /* Table 12 byte 19: 0=Maj .. 0x22=cancel */
    uint8_t chord_mute[5];     /* Table 12 bytes 13-17 (Chord Mute Part
                                   1-5), 5 bitmask bytes covering 40 chord
                                   types total - see the spec for which
                                   bit is which chord in each byte */

    /* Ctb2 only (Table 13 bytes 20/21) - the note boundaries splitting
       the keyboard into up to 3 ranges below. For a Ctab entry (is_ctb2
       == 0, single range, no split), these are left 0/0x7F (the spec's
       own "unused" sentinels) and only range_mid is populated. */
    uint8_t mid_low_note;      /* 0 = no separate low-notes range */
    uint8_t mid_high_note;     /* 0x7F = no separate high-notes range */
    sty_ntt_range_t range_low, range_mid, range_high;
} sty_casm_entry_t;

typedef struct {
    /* From the Track Name meta-event after SFF1/SFF2. The spec doesn't
       state a maximum length (unlike CASM's 8-char channel Name field);
       real files were seen storing the original source filename here,
       so this is sized generously and simply truncates anything longer. */
    char style_name[64];
    int is_sff2;             /* 0 = SFF1, 1 = SFF2 (see the file header comment) */

    /* The setup block: everything from tick 0 up to the first recognized
       section marker found in the file (in file order, not canonical
       order) - the SFF/SInt initialization data (default Program Change,
       Control Change, sysex) that must run once before any style part. */
    uint32_t setup_end_tick;

    /* Raw bytes of the last Set Tempo / Time Signature meta-event seen
       before setup_end_tick - copied verbatim into sty_to_smf()'s output,
       no reinterpretation needed.

       Time Signature is normally exactly one, in the setup block. Set
       Tempo is NOT: a file commonly carries many more after the setup
       block, concentrated in Ending sections and occasionally Intro,
       never Main or Fill - real ritardando/accelerando curves, not
       redundant restatements. This field and sty_to_smf() capture and
       emit only the setup-block value, ignoring every later Set Tempo,
       mirroring stl_to_smf()'s single fixed tempo for the whole file.
       The setup block's tempo is the style's nominal tempo; a
       section-specific expressive curve is detail this library does not
       reproduce. */
    int has_tempo;
    uint8_t tempo_data[3];
    int has_timesig;
    uint8_t timesig_data[4];

    sty_section_range_t sections[STY_SEC_COUNT];

    /* Indexed by DESTINATION MIDI channel 0-15 (channel 1-16) - see
       channel_remap below. */
    sty_channel_label_t channel_label[16];

    /* Per-style-part source-channel -> destination-channel remap, from
       CASM's Ctab/Ctb2 "Destination channel" field (Table 12), scoped to
       whichever style parts that CSEG's Sdec structure names. Identity
       (channel_remap[s][c] == c) unless CASM says otherwise. This is a
       genuinely necessary piece of CASM, not covered by the "no live
       transposition" scope decision: real sample files were found where
       DIFFERENT style parts record the same accompaniment part (e.g.
       "Bass") on DIFFERENT source channels, and only this table says so -
       without it, the same instrument would be split across multiple,
       inconsistently-numbered output tracks depending on which style part
       it came from. This is a channel reassignment, not a pitch/harmony
       transformation, so it doesn't reintroduce live chord-transposition. */
    uint8_t channel_remap[STY_SEC_COUNT][16];

    /* Per-style-part-group, per-SOURCE-channel CASM Ctab/Ctb2 data -
       Source Root/Chord Type, Chord Mute, NTR, NTT, Note Low/High Limit
       (see sty_casm_entry_t) - scoped by the same Sdec-named style-part
       grouping as channel_remap above, indexed the same way (by SOURCE
       channel, since that's what the Ctab/Ctb2 structure itself
       describes). casm[s][c].present == 0 wherever CASM has no entry for
       that (style part, source channel) pair. */
    sty_casm_entry_t casm[STY_SEC_COUNT][16];

    /* The underlying parsed MIDI section (format 0, 1 track). Owned by
       this struct; freed by sty_free(). sty_to_smf() reads events
       directly from here. */
    smf_t *midi;
} sty_file_t;

/* Default part name for a channel (Table 32), used when CASM is absent
   or silent about that channel. channel is 0-based (0-15). Returns "" for
   a channel outside 8-15 (channels 9-16 in 1-based MIDI numbering). */
const char *sty_channel_default_name(int channel);

sty_file_t *sty_load_file(const char *path, sty_status_t *out_status);
sty_file_t *sty_load_memory(const uint8_t *buf, size_t len, sty_status_t *out_status);
void sty_free(sty_file_t *sty);

/* Writes a human-readable GCV report for this style to `out_path`
   (UTF-8 text, overwritten if it exists) - what sty2mid's --gcv option
   produces alongside the .mid.

   For each of the six accompaniment parts Ac1-Ac6 it lists, per style
   part, the COMPLETE CASM Ctab/Ctb2 mid-range entry that governs that
   OUTPUT channel - RTR, NTR, NTT, High Key, Note Low/High Limit - not
   just the RTR == 01/02 answer the converter actually consumes, so a
   reader can see exactly how much of the source attribute is being
   used.  Resolving "which CASM entry governs this output channel"
   needs the same source->output channel composition the --sra 1
   emitter performs, which is why this lives here rather than in the
   tool.  `source_name` and `mid_name` are written into the header as
   provenance and may be NULL.

   Returns STY_OK, or STY_ERR_IO if the file could not be written. */
sty_status_t sty_write_gcv_report(const sty_file_t *sty,
                                   const char *source_name,
                                   const char *mid_name,
                                   const char *out_path);

/* Converts to an smf_t: format 1, one leading meta track (style name,
   tempo, time signature, and a Marker per style part) plus one track per
   MIDI channel that has any events, in the canonical order given by
   sty_section_t. Every recognized style part present in the file is
   played exactly once (no repetition of Main sections, no attempt to
   simulate the "repeat until changed" behavior real hardware gives
   them), in the original recorded (source) chord, with no live
   transposition - see the file header comment.

   Before each style part's own recorded events, its channels are first
   reset to the setup block's Program Change / Control Change / Pitch
   Bend values - the spec's own 5.1.1.1 documents this as the "newer
   instrument" (e.g. Tyros 4/5) behavior: "the SInt section is executed
   every time a style section is selected. The effect of this is that
   the default is used in all sections that do not have data at the
   beginning of the section." Older instruments instead let a channel's
   last setting simply persist across style parts until overridden
   again. This converter picks the newer-instrument behavior as the
   more broadly correct default, since it doesn't silently depend on
   which style part happened to play right before another in THIS
   particular walkthrough ordering.

   Returns NULL on error (check *out_status). */
smf_t *sty_to_smf(const sty_file_t *sty, smf_status_t *out_status);

/* Experimental alternate layout, for side-by-side comparison with the
   .STL ("SRA 節奏格式") container-expansion shape - NOT a claim that
   .STY actually works this way (it doesn't: no chord x3 repetition, no
   basic/advanced axis, and Fill AA/BB/CC/DD are each bound 1:1 to a
   single Main rather than shared across a basic/advanced pair the way
   .STL's Fill->Original/Fill->Variation codes are; this is a
   numeric-slot-count match only, not a structural one).
   Re-emits the exact same style parts as sty_to_smf(), just in the
   order that lines up with the SRA skeleton's single-chord row layout
   (IntroA->MainA->FillInA->MainB->FillInB->EndingA->IntroB->MainC->
   FillInC->MainD->FillInD->EndingB->IntroC->EndingC->IntroD->EndingD->
   FillInE), mapping each SRA letter to the .STY section of the same
   letter (Fill AA/BB/CC/DD -> FillInA/B/C/D, the PSR-8000-only Fill AB
   -> FillInE, since it's the one Fill with no single Main of its own,
   matching FillInE's own "no paired Main" shape in .STL's second
   container). "Fill In BA" (Break) has no SRA slot at all, so it is
   appended at the very end, after EndingD, rather than silently
   dropped. Returns NULL on error (check *out_status). */
smf_t *sty_to_smf_sra(const sty_file_t *sty, smf_status_t *out_status);

/* "SRA 節奏格式" stage 1 for .STY - builds on stage 0 (sty_to_smf_sra(),
   itself untouched by this function) in two ways:
   - copies the entire single-chord walkthrough three times in a row,
     labeled " (Major)"/" (minor)"/" (7th)" (matching stl_chord_name()'s
     exact text), so the output's shape lines up with .STL's native
     x3-chord walkthrough. The three copies are byte-for-byte identical
     content under three different labels - NOT a claim that .STY
     actually has 3 distinct chord variants - purely so the two formats'
     --sra output can be compared side by side.
   - within each of those three copies, expands Main A/B/C/D to their
     LCM (each looped as a whole) - the .STY analogue of .STL stage 1's
     Main-LCM rule. .STY has no analogue of .STL stage
     1's OTHER rule (per-part blank-measure filling - a .STY section has
     no per-channel declared length separate from its own tick span, so
     there's nothing to fill within one), and needs no validation/
     rejection step either: a .STY section's length IS its actual tick
     span, so every value folded into the LCM always divides it evenly
     by construction.
   Returns NULL on error (check *out_status). */
smf_t *sty_to_smf_sra1(const sty_file_t *sty, smf_status_t *out_status);

#ifdef __cplusplus
}
#endif

#endif /* STY_H */
