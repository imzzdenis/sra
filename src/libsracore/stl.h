/*
 * stl.h - reader for Roland-style ".STL" auto-accompaniment style/pattern
 * files, and a converter to the smf_t model from smf.h so a parsed .STL
 * can be written out as a standard .mid file.
 *
 * UNLIKE smf.h/smf.c (a straight implementation of the published MMA
 * "Standard MIDI Files 1.0" spec), THIS FORMAT IS UNDOCUMENTED. What
 * follows is a reverse-engineered description. Confidence varies by
 * field; the per-field notes below say where it is low.
 *
 * ------------------------------------------------------------------
 * File layout
 *
 *   0..17    style name, ASCII, padded with spaces or NUL bytes to 18
 *            bytes. Begins with a 2-character magic - "G8" or "EV",
 *            structurally identical - then the human-readable name.
 *   18       always 120 (0x78). Meaning unresolved.
 *   19       always 0. Meaning unresolved.
 *   20..21   TEMPO, big-endian uint16 divisor D:
 *                tempo_bpm = round(500000 / D)
 *            The resulting range is roughly 55-212 BPM.
 *   22..23   uint16 LE, always 120 (0x0078). Not used.
 *   24..55   16 x (nn, dd) byte pairs - time signatures, one per
 *            "section" slot, following the SMF Time Signature meta-event
 *            convention (dd is the denominator's power-of-two exponent).
 *            All 16 entries are identical within a file: one style has
 *            one time signature throughout.
 *   56..57   2-byte marker, always 00 03. Purpose unknown.
 *
 *   58..1593     384 x uint32 LE - the ADDRESS TABLE. Entry nr is either
 *                a sentinel meaning "this slot is unused", or a byte
 *                offset where a track's data begins.
 *
 *                THERE IS NO FIXED SENTINEL VALUE. Different export
 *                tools write different junk there, some of it
 *                effectively arbitrary. A sentinel can only be defined
 *                in the negative: an address is a sentinel when it does
 *                not resolve to a valid record - out of bounds, or the
 *                bytes it points at are not a valid special record.
 *                This reader tests that condition directly rather than
 *                matching a list of known values.
 *
 *   1594..2361   384 x uint16 LE - the DECLARED LENGTH table. The low
 *                byte of entry nr encodes a declared length as
 *                2*bars - 1, so it is odd whenever it decodes cleanly.
 *                One "bar" is a FIXED 480-tick unit (4 beats at 120
 *                PPQN), independent of the file's own time signature:
 *
 *                    declared_bars = (low_byte + 1) / 2
 *
 *                The high byte is not explained by declared length and
 *                is left undecoded.
 *
 *   2362..3129   384 x uint16 LE - the LENGTH TABLE. Entry nr gives the
 *                byte length of the track at address_table[nr], so the
 *                track occupies
 *                [address_table[nr], address_table[nr] + length_table[nr]).
 *
 *   Track data starts at offset 3130 or later: the fixed header plus all
 *   three 384-entry tables is exactly 3130 bytes.
 *
 * ------------------------------------------------------------------
 * What a slot index means
 *
 *   The 384 slots are 8 parts x (8 arrangement codes x 2 basic/advanced)
 *   x 3 chord types:
 *
 *     part (nr / 48)      0=drums, 1=bass, 2..7=ac1..ac6. "Ac1"-"Ac6" is
 *                         this library's placeholder naming; the official
 *                         names are "Backing 1".."Backing 6", with
 *                         "Backing bass" and "Backing drums" for the
 *                         other two. The per-record `tag` byte matches
 *                         this part number.
 *
 *     arrangement_code    0=intro, 1=original, 2=variation,
 *     (low 3 bits)        3=variation2, 4=fill->original,
 *                         5=fill->variation, 6=fill->variation2,
 *                         7=ending.
 *
 *                         Codes 3 and 6 name a second variation and the
 *                         fill leading into it. Where a file carries data
 *                         under either, that data duplicates
 *                         variation / fill->variation exactly, so
 *                         stl_to_smf() omits them from its playback
 *                         order. The real 4-variation mechanism is the
 *                         second container, below.
 *
 *     chord_type (nr % 3) 0=Major, 1=minor, 2=seventh. Many
 *                         part/arrangement combinations use the
 *                         IDENTICAL address for all 3 chord types;
 *                         harmonic parts usually have 3 distinct ones.
 *
 * ------------------------------------------------------------------
 * Second container (4-variation styles)
 *
 *   A file may be TWO complete, independently addressed instances of
 *   everything above placed back to back, with no gap. The second one
 *   starts at the byte following the highest address+length the first
 *   one's tables reference, and re-begins with its own magic, header and
 *   three tables; every offset inside it is counted from its own start.
 *
 *   This is how a 4-variation style holds its extra two variations: the
 *   four are spread across both containers' basic/advanced axis, two per
 *   container. The second container never holds Main-type content
 *   (original/variation). It may hold Fill-type content, in its basic
 *   axis only, and when it does both fill types are present together.
 *
 * ------------------------------------------------------------------
 * Track record format
 *
 *   Each track is a run of 6-byte records:
 *
 *       [ delta ][ b1 ][ tag ][ b3 ][ b4 ][ b5 ]
 *
 *   `delta` places the NEXT record, not its own. A record is attributed
 *   at the tick accumulated from everything before it; only afterwards
 *   does its own delta advance the clock. EVERY record consumes delta,
 *   not just notes - Control Change and Pitch Bend runs are commonly
 *   interleaved with notes throughout a track, and a parser that
 *   advances only on note records desyncs every later note.
 *
 *   One byte holds 0-255, so a gap of 255+ ticks is spread across a
 *   chain of 0x80 filler records placed immediately AFTER the record
 *   whose forward gap they complete: as many 255s as needed, the last
 *   carrying the remainder (or a further 255 when the gap is an exact
 *   multiple - never a trailing 0).
 *
 *   `tag` (byte 2) is constant across every record in one track, except
 *   the terminator, and matches the part derived from the slot index.
 *
 *   `b1` dispatches the rest of the record:
 *
 *   - b1 < 0x80: a NOTE record. b1 = MIDI note number, b3 = velocity,
 *     b5 = gate length in ticks (0-255 per raw record).
 *
 *     A note whose true gate exceeds 255 ticks is split into a chain of
 *     records for the same note number: every record but the last has
 *     b5 == 255 (saturated), and the last gives the real remainder.
 *     b4 bit 0x80 marks a continuation, but it is redundant - bit 0x80
 *     set implies b5 == 255 and vice versa - so this parser merges a
 *     chain purely by tracking, per note number, whether the note is
 *     currently "open" (last-seen b5 == 255). A continuation record's
 *     own b3 is not meaningful velocity and is ignored; the chain's
 *     velocity comes from the record that opened it. stl_note_t.gate
 *     holds the reconstructed total, which can exceed 255.
 *
 *     b4 bits 0x40 and 0x08 appear on both head and continuation
 *     records, independent of bit 0x80, and are undecoded; they are
 *     exposed as-is in the merged note's flags, with bit 0x80 cleared.
 *
 *   - b1 == 0x8F: end-of-track marker. Its tag/b3/b4/b5 are unreliable
 *     and ignored.
 *   - b1 == 0xE5: Program Change, program number = b4. Not always the
 *     first record nor exactly one per track - a mid-performance
 *     instrument change. b3 holds a small value (2, 3 or 4) whose
 *     purpose is unresolved and which is not converted.
 *   - b1 == 0xE6: Control Change, controller = b4, value = b5. Commonly
 *     appears in long smoothly ramping runs - a real-time performance
 *     curve, not just initial patch setup.
 *   - b1 == 0xEB: Pitch Bend, b4 = LSB, b5 = MSB of the standard 14-bit
 *     value (0-16383, centre 8192). b3 unused.
 *   - b1 == 0xEA: NRPN, b3 = MSB, b4 = LSB, b5 = data. Rare. Recognized
 *     so its delta is consumed, but not converted: the target parameter
 *     is unknown.
 *   - b1 == 0x80: delta-continuation filler. Remaining fields are 0. Not
 *     an event of its own, but its delta must still be consumed.
 *   - b1 == 0x8A: "Adaptive Chord Voicing" (ACV). b3/b4/b5 are always
 *     0/0x80/0x80. A real, named message type rather than filler, but
 *     its payload is undecoded, so it converts to no MIDI output.
 *     Unlike the other unconverted cases, the reader records every
 *     occurrence verbatim (raw b3/b4/b5, tick-stamped) into the parsed
 *     track rather than discarding it. Because all three payload bytes
 *     are constant, no byte can distinguish instances: any meaning has
 *     to come from the event's presence. It behaves as a track-level
 *     declaration - every occurrence sits at tick 0 of its own track.
 *   - any other b1 >= 0x80: falls back to Program Change when b3 == 3,
 *     otherwise Control Change.
 *
 * ------------------------------------------------------------------
 * Confidence
 *
 *   HIGH    the table layout and slot-index decomposition; note,
 *           Program Change, Control Change and Pitch Bend semantics;
 *           the declared-length encoding and its fixed 480-tick unit;
 *           the continuation mechanism; delta placing the next record;
 *           the tempo formula; the second-container mechanism.
 *   MEDIUM  arrangement codes 3/6 as "variation2"; b1 == 0x8A as a real
 *           named message type.
 *   LOW     the declared-length table's high byte; header fields 18/19;
 *           b4 bits 0x40/0x08; the Program Change record's b3; NRPN's
 *           target parameter.
 *
 *   Treat stl_to_smf() output as a best-effort approximation, not a
 *   guaranteed-faithful conversion.
 */
#ifndef STL_H
#define STL_H

#include <stddef.h>
#include <stdint.h>

#include "smf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    STL_OK         = 0,
    STL_ERR_ARG    = -1,
    STL_ERR_MEMORY = -2,
    STL_ERR_IO     = -3,
    STL_ERR_FORMAT = -4,

    /* stl_to_smf_sra1() only: this file doesn't meet stage 1's documented
       preconditions (any Fill-type segment longer than 1 bar, Main
       A/B/C/D's LCM over 16 bars, a Main segment where some part's
       declared_bars doesn't evenly divide the segment's bar count, or
       IntroA/B/C/D or EndingA/B/C/D disagreeing in bar count/presence
       between the three chords). Rejected rather than guessed at. */
    STL_ERR_IRREGULAR = -5
} stl_status_t;

const char *stl_strerror(stl_status_t code);

#define STL_NUM_TIMESIG 16
#define STL_NUM_PARTS   8
#define STL_NUM_SLOTS   384 /* STL_NUM_PARTS * 8 arrangement-codes * 2 (basic/advanced) * 3 chords */

typedef enum {
    STL_PART_DRUMS = 0,
    STL_PART_BASS  = 1,
    STL_PART_AC1   = 2,
    STL_PART_AC2   = 3,
    STL_PART_AC3   = 4,
    STL_PART_AC4   = 5,
    STL_PART_AC5   = 6,
    STL_PART_AC6   = 7
} stl_part_t;

/* See the "arrangement_code" doc above: 3 and 6 name "Variation2" and
   "Fill->Variation2". */
typedef enum {
    STL_ARR_INTRO        = 0,
    STL_ARR_ORIGINAL     = 1,
    STL_ARR_VARIATION    = 2,
    STL_ARR_CODE3        = 3,
    STL_ARR_FILL_TO_ORIG = 4,
    STL_ARR_FILL_TO_VAR  = 5,
    STL_ARR_CODE6        = 6,
    STL_ARR_ENDING       = 7
} stl_arrangement_t;

typedef enum {
    STL_CHORD_MAJOR   = 0,
    STL_CHORD_MINOR   = 1,
    STL_CHORD_SEVENTH = 2
} stl_chord_t;

/* Human-readable label helpers, e.g. for building track names. Never
   return NULL. */
const char *stl_part_name(stl_part_t part);
const char *stl_arrangement_name(stl_arrangement_t arr);
const char *stl_chord_name(stl_chord_t chord);

/* Decodes stl_file_t::tempo_divisor into a real tempo in BPM - see the
   offset-20..21 file layout comment above. */
int stl_tempo_bpm(uint16_t tempo_divisor);

/* A Program Change / Control Change / Pitch Bend event, timestamped like a
   note (see stl_note_t) since these are commonly interleaved with notes
   throughout a track, not confined to its start - see the b1 dispatch
   list in the file layout comment above. */
typedef enum {
    STL_CTRL_PROGRAM_CHANGE = 0, /* data1 = GM program number, data2 unused */
    STL_CTRL_CONTROL_CHANGE = 1, /* data1 = CC number, data2 = value */
    STL_CTRL_PITCH_BEND     = 2  /* data1 = LSB, data2 = MSB of the 14-bit value */
} stl_ctrl_kind_t;

typedef struct {
    uint32_t tick;    /* absolute tick position within this track, from its own start */
    stl_ctrl_kind_t kind;
    uint8_t data1;
    uint8_t data2;
} stl_ctrl_event_t;

/* A raw "Adaptive Chord Voicing" event (b1 == 0x8A - see the b1 dispatch
   list in the file layout comment above). Its payload is not decoded by
   this library (nor by the external source that named it), so there is
   nothing meaningful to convert into a MIDI event - stl_to_smf() ignores
   these entirely. The reader still records them (rather than silently
   discarding them like the still-unidentified 0x80 no-op) since it IS a
   real, named event type, not filler; b3/b4/b5 are kept as raw record
   bytes for whenever the payload gets decoded.

   All three payload bytes are CONSTANT: b3=0, b4=0x80, b5=0x80. With no
   byte-level variation at all, none of them can be a flag toggling
   between states - whatever this event means, the information is in the
   fact that it occurs, not in any byte it carries. A track carrying ACV
   holds its notes far longer than one without, consistent with the
   "Adaptive Chord Voicing" name describing a sustained/pad-style playing
   mode; that is an association, not a decoded meaning.

   It behaves as a once-per-track declaration rather than a scattered
   live-performance event: every occurrence sits at tick 0 of its own
   track, and a track's ACV presence is consistent across all three chord
   copies of the same (part, arrangement, basic/advanced, container)
   segment. Closer in spirit to Program Change's "this segment uses
   instrument X" than to a CC ramp's continuously-varying data. */
typedef struct {
    uint32_t tick;    /* absolute tick position within this track, from its own start */
    uint8_t b0;       /* the record's own delta - NOT part of the ACV payload; kept so
                          the complete 6-byte record can be reported verbatim. The
                          only byte of the record that ever varies */
    uint8_t b2;       /* the track tag byte - always 0 */
    uint8_t b3;       /* always 0 */
    uint8_t b4;       /* always 0x80 */
    uint8_t b5;       /* always 0x80 */
} stl_acv_event_t;

/* One note event, already merged from any "continuation" records the raw
   format used to represent a duration too long for one record - see the
   b4 bit-0x80 "continuation" mechanism in the file layout comment above.
   See "Confidence summary" above regarding velocity/gate. */
typedef struct {
    uint32_t tick;        /* absolute tick position within this track, from its own start */
    uint8_t note;         /* MIDI note number, 0-127 */
    uint8_t velocity;     /* 0-127, clamped (see header comment); taken from
                              the record that started this note, continuation
                              records' own b3 byte is not meaningful velocity
                              and is ignored */
    uint32_t gate;        /* duration in ticks - the sum of every chained
                              continuation record's contribution, so this can
                              exceed the 0-255 range any single raw record
                              could represent */
    uint8_t flags;        /* the head record's b4 byte with bit 0x80 (the
                              continuation marker, already consumed during
                              merging) cleared - remaining undecoded bits
                              0x40/0x08 exposed as-is */
} stl_note_t;

typedef struct {
    uint32_t file_offset;  /* byte offset of this track in the source file (diagnostic) */
    uint32_t length;        /* byte length of this track, from the explicit length table */
    uint8_t tag;             /* per-track part identifier read from the records themselves;
                                 redundant with `part` below, kept as a cross-check */

    /* Identity of the FIRST address-table slot (in table order) that
       referenced this physical track - for labeling only; the same track
       is often shared by several slots (see file layout comment above). */
    stl_part_t part;
    stl_arrangement_t arrangement;
    int advanced;            /* 0 = basic, 1 = advanced variant of `arrangement` */
    stl_chord_t chord;

    /* Declared length, in fixed 480-tick ("always 4/4") bars, from the
       FIRST slot that referenced this track - see the offset-1594 file
       layout comment above. -1 if that slot's declared-length byte didn't
       decode cleanly (rare - see stl.h). Other slots sharing this same
       physical track occasionally declare a different length (seen mostly
       for "Ending" arrangement slots) - check stl_file_t::slots directly
       if you need the length as declared by a SPECIFIC slot rather than
       the first one. */
    int declared_bars;

    /* Program Change / Control Change / Pitch Bend events, in the order
       they appear in the track (which is already tick-ascending - unlike
       `notes`, these never need re-sorting after parsing). */
    stl_ctrl_event_t *ctrl_events; /* dynamic array, owned */
    uint32_t ctrl_count;
    stl_note_t *notes;      /* dynamic array, owned */
    uint32_t note_count;

    /* Raw Adaptive Chord Voicing events (b1 == 0x8A), recorded but not
       used by stl_to_smf() - see stl_acv_event_t. */
    stl_acv_event_t *acv_events; /* dynamic array, owned */
    uint32_t acv_count;
} stl_track_t;

/* One of the 384 address-table entries, decoded. track_index is -1 for an
   unused (sentinel) slot, otherwise an index into stl_file_t::tracks (many
   slots commonly share the same track_index - see file layout above). */
typedef struct {
    stl_part_t part;
    stl_arrangement_t arrangement;
    int advanced;
    stl_chord_t chord;
    int track_index;
    int declared_bars; /* this slot's own declared length in fixed 480-tick
                           bars, -1 if undetermined - see the offset-1594
                           file layout comment above. Populated even for an
                           unused (sentinel) slot; check track_index == -1
                           to tell whether the slot is actually in use. */
} stl_slot_t;

typedef struct {
    char name[19];                        /* NUL-terminated, trimmed */
    uint8_t header_field_18;               /* raw byte, see file layout comment; always 120 */
    uint8_t header_field_19;               /* raw byte, see file layout comment; always 0 */
    uint16_t tempo_divisor;                /* raw big-endian value of the offset-20/21 byte pair -
                                                see the offset-20..21 file layout comment for the
                                                tempo_bpm = round(500000/tempo_divisor) formula;
                                                stl_to_smf() applies it, this raw form is exposed
                                                for diagnostics/verification */
    uint8_t time_sig_num[STL_NUM_TIMESIG];
    uint8_t time_sig_den_pow2[STL_NUM_TIMESIG]; /* SMF dd convention: denom = 2^dd */

    stl_slot_t slots[STL_NUM_SLOTS];       /* all 384 address-table entries, decoded */
    stl_track_t *tracks;                  /* unique physical tracks, owned */
    uint32_t track_count;

    /* A SECOND, complete, independently-structured 384-slot container
       (identical byte layout to the primary one above - another "G8" magic,
       header, time-signature table, and address/declared-length/length
       tables - all relative to its OWN start, not the whole file), found
       immediately after the primary container's last referenced byte, with
       no gap and no leftover trailing bytes.

       The format documents FOUR variations per division
       (Intro/Main/Fill/Ending), not the two (basic/advanced) a single
       container can represent - see STL_ARR_INTRO through
       STL_ARR_ENDING above. Rather than inventing a new on-disk
       structure for the other two, a second full container of the same
       shape is concatenated after the first, and the 4 variations are
       spread across BOTH containers' basic/advanced axis, 2 each.

       What is NOT established: a general rule mapping a specific
       variation number (1-4) onto a (container, basic/advanced) pair.
       Equal-length variations cannot be told apart by inspection.

       stl_to_smf() appends a second full walkthrough of this
       container's content, when present, after the primary container's,
       labelling it distinctly in track/segment names rather than
       claiming a variation number it cannot determine - see
       stl_to_smf(). */
    int has_variation2;
    stl_slot_t slots2[STL_NUM_SLOTS];
    stl_track_t *tracks2;
    uint32_t track_count2;
} stl_file_t;

stl_file_t *stl_load_file(const char *path, stl_status_t *out_status);
stl_file_t *stl_load_memory(const uint8_t *buf, size_t len, stl_status_t *out_status);
void stl_free(stl_file_t *stl);
/* Writes a human-readable GCV report for this style to `out_path`
   (UTF-8 text, overwritten if it exists) - what stl2mid's --gcv option
   produces alongside the .mid.

   For each of the six accompaniment parts Ac1-Ac6 it lists every
   (part x arrangement x chord) track with that track's COMPLETE, raw
   ACV records - all six bytes of each 0x8A record plus its tick, not
   just the acv_count > 0 answer the converter actually consumes - so a
   reader can see exactly how much of the source attribute is being
   used.  `source_name` and `mid_name` are written into the header as
   provenance and may be NULL.

   Returns STL_OK, or STL_ERR_IO if the file could not be written. */
stl_status_t stl_write_gcv_report(const stl_file_t *stl,
                                   const char *source_name,
                                   const char *mid_name,
                                   const char *out_path);

/*
 * Converts a parsed .STL to a new smf_t: format 1, PPQN division, ONE MIDI
 * track per PART that has any real data (at most 8 - Drums, Bass, Ac1-Ac6 -
 * fewer if a part is entirely unused in this file), plus a leading meta
 * track carrying tempo/time-signature/name and a Marker at the start of
 * every segment (see below). A part with no real data anywhere in the
 * file gets no track at all.
 *
 * Since the source format is a bank of interchangeable, mutually exclusive
 * patterns (not a linear song - see stl.h), this reconstructs a linear
 * "walkthrough" of the whole style: every (basic/advanced, chord-type,
 * arrangement) combination that has real data in at least one part is
 * treated as one SEGMENT, placed on the shared timeline in this fixed,
 * OUTERMOST-TO-INNERMOST order (basic before advanced; within each, Major
 * before minor before seventh; within each of those, the full arrangement
 * sequence):
 *
 *   basic, then advanced
 *     x Major, minor, then seventh
 *       x Intro, Original, Fill->Variation, Variation, Fill->Original, Ending
 *         (this order - not the arrangement_code numeric order - comes
 *         from Roland's own "Style Converter" tool manual, which
 *         documents it as how the source material is authored; codes 3
 *         and 6 are omitted - no identified role, see stl.h)
 *
 * i.e. the complete basic/Major walkthrough (Intro..Ending) plays first,
 * then the complete basic/minor walkthrough, then basic/seventh, then the
 * three advanced walkthroughs in the same chord order.
 *
 * A segment with no data in ANY part is skipped entirely (no gap left on
 * the timeline). Every segment starts exactly on a bar boundary: each
 * segment's length is the LONGEST declared_bars among the parts that
 * contribute to it (see stl_track_t), always a whole number of the fixed
 * 480-tick bar unit, so the next segment's start is bar-aligned too. A
 * part with no data for a given segment is simply silent for that
 * segment's duration in its own track - its next segment (whenever it
 * next has data) still starts at that segment's own correct bar-aligned
 * position on the shared timeline, so all parts remain aligned to each
 * other segment-by-segment even though any single part's track may have
 * gaps. This includes a part whose own declared_bars is SHORTER than the
 * segment's: it plays its own recorded content once, starting at the
 * segment's start, then goes quiet for whatever's left of the segment -
 * it is NOT looped/repeated to fill the remaining length (see the
 * Confidence Summary for why an earlier version of this library did loop
 * such parts, and why that was reverted).
 *
 * Each contributing part's Program Change / Control Change / Pitch
 * Bend events (see stl_ctrl_event_t) are placed at their own recorded tick
 * within the segment, same as notes - not all dumped at the segment's
 * start - since the source data commonly interleaves them with notes
 * throughout a track (e.g. a Pitch Bend sweep or a Control Change swell).
 * A Program Change is only actually written to the output track when the
 * program differs from whatever this part's last Program Change (in any
 * earlier segment) set it to, to avoid redundant repeats.
 *
 * Channel assignment is fixed, not a heuristic: STL_PART_DRUMS always maps
 * to channel 10 (index 9) - this is a reliably-identified structural part
 * of the format (see stl.h), not a guess from note ranges. Every other
 * part gets its own fixed channel (Bass=1, Ac1=2, ..., Ac6=7 in 1-based
 * numbering).
 *
 * The PPQN used for the output file's division is 120 (STL_PPQN). The tempo
 * is stl_tempo_bpm(stl->tempo_divisor) - see the offset-20..21 file layout
 * comment above for the formula and how it was verified.
 */
smf_t *stl_to_smf(const stl_file_t *stl, smf_status_t *out_status);

/* "SRA 節奏格式" stage 0 - the same walkthrough as stl_to_smf(), kept at
   the full Major/minor/seventh chord loop: the SRA skeleton is defined
   with "x3 種和弦" and .STL genuinely has 3 distinct chord variants to
   show (unlike .STY, which only has one native chord and needs
   sty_to_smf_sra1() to artificially triple it just to reach this same
   skeleton shape). This function's output is therefore identical to
   stl_to_smf()'s - it exists only to label the walkthrough explicitly as
   "SRA stage 0" for side-by-side comparison with .STY's. Returns NULL on
   error (check *out_status). */
smf_t *stl_to_smf_sra(const stl_file_t *stl, smf_status_t *out_status);

/* "SRA 節奏格式" stage 1 - builds on stage 0 (stl_to_smf_sra(), itself
   untouched by this function; same full x3-chord loop kept): within a
   Main segment ONLY, fills a part's blank measures by repeating its own
   earlier bars wherever the gap is an exact multiple (Intro/Fill/Ending
   are never filled this way - their blank measure's multiple
   relationship is never validated), expands MainA/B/C/D to a single
   GLOBAL LCM folded across all three chords (12 values, not 4 - every
   Main segment in the output ends up the same length regardless of
   chord, each looped as a whole), and rejects the whole file (STL_ERR_IRREGULAR)
   rather than guessing at a fill when any Fill-type segment is >1 bar
   (any chord), the global Main LCM is >16, a Main segment's blank
   measure isn't an exact multiple (any chord), or IntroA/B/C/D or
   EndingA/B/C/D disagrees in bar count or presence between the three
   chords.
   Note out_status here is stl_status_t, not the smf_status_t
   stl_to_smf()/stl_to_smf_sra() use - this function's distinguishing
   failure mode is STL-specific, not an SMF-writing problem. Returns NULL
   on error (check *out_status). */
smf_t *stl_to_smf_sra1(const stl_file_t *stl, stl_status_t *out_status);

#ifdef __cplusplus
}
#endif

#endif /* STL_H */
