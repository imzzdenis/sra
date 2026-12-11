/*
 * stl.c - see stl.h for the full format write-up and confidence levels.
 */
#include "stl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STL_HEADER_SIZE 58u
#define STL_RECORD_SIZE 6u
/* Known "this slot is unused" sentinel values. Which one a file uses
   depends on the export tool that wrote it; a file uses one value
   consistently and never mixes two. These are NOT exhaustive - see
   STL_IS_SENTINEL below. */
#define STL_UNUSED_SENTINEL_1 0x0A00418Cu
#define STL_UNUSED_SENTINEL_2 0x8C0A6F4Cu
#define STL_UNUSED_SENTINEL_3 0xFFFFFFFFu
#define STL_UNUSED_SENTINEL_4 0x004227C8u
#define STL_UNUSED_SENTINEL_5 0x0A0074ACu
#define STL_UNUSED_SENTINEL_6 0x0A005788u
/* Another export tool's choice; readable as ASCII "Pau ", so almost
   certainly leaked uninitialized buffer content rather than a deliberate
   constant. */
#define STL_UNUSED_SENTINEL_7 0x50617520u
#define STL_IS_SENTINEL(v) ((v) == STL_UNUSED_SENTINEL_1 || (v) == STL_UNUSED_SENTINEL_2 || \
                             (v) == STL_UNUSED_SENTINEL_3 || (v) == STL_UNUSED_SENTINEL_4 || \
                             (v) == STL_UNUSED_SENTINEL_5 || (v) == STL_UNUSED_SENTINEL_6 || \
                             (v) == STL_UNUSED_SENTINEL_7)
#define STL_END_MARKER 0x8Fu

/* The b1 (event-type dispatch byte) values - see the file layout
   comment in stl.h. */
#define STL_B1_PROGRAM_CHANGE 0xE5u
#define STL_B1_CONTROL_CHANGE 0xE6u
#define STL_B1_PITCH_BEND     0xEBu
#define STL_B1_NRPN           0xEAu
#define STL_B1_NOOP_1         0x80u
#define STL_B1_ACV            0x8Au /* "Adaptive Chord Voicing" - named by an
                                        external independent source; payload
                                        still not decoded, see stl.h */

/* The three 384-entry tables that follow the 58-byte fixed header - see
   the file layout comment in stl.h. */
#define STL_AREASIZE 768u /* = 384 entries * 2 bytes */
#define STL_ADDR_TABLE_OFFSET STL_HEADER_SIZE            /* 384 x uint32 LE */
#define STL_DECLARED_LEN_TABLE_OFFSET (STL_HEADER_SIZE + 2u * STL_AREASIZE) /* 384 x uint16 LE */
#define STL_LEN_TABLE_OFFSET  (STL_HEADER_SIZE + 3u * STL_AREASIZE) /* 384 x uint16 LE */
#define STL_TABLES_END        (STL_HEADER_SIZE + 4u * STL_AREASIZE)

/* ==================================================================== */


#define SRA1_MAIN_MAX_BARS 16
#define STL_STR_INNER(x) #x
#define STL_STR(x) STL_STR_INNER(x)

const char *stl_strerror(stl_status_t code) {
    switch (code) {
        case STL_OK:         return "success";
        case STL_ERR_ARG:    return "invalid argument";
        case STL_ERR_MEMORY: return "memory allocation failure";
        case STL_ERR_IO:     return "file I/O error";
        case STL_ERR_FORMAT: return "input does not look like a recognized .STL file";
        case STL_ERR_IRREGULAR:
#if SRA1_MAIN_LCM
            return "file structure too irregular for SRA stage 1 "
                   "(Fill >1 bar, Main LCM >" STL_STR(SRA1_MAIN_MAX_BARS)
                   ", or Intro/Ending inconsistent across chords)";
#else
            return "file structure too irregular for SRA stage 1 "
                   "(Fill >1 bar, Main >" STL_STR(SRA1_MAIN_MAX_BARS)
                   ", or Intro/Ending inconsistent across chords)";
#endif
        default:             return "unknown error";
    }
}

const char *stl_part_name(stl_part_t part) {
    switch (part) {
        case STL_PART_DRUMS: return "Drums";
        case STL_PART_BASS:  return "Bass";
        case STL_PART_AC1:   return "Ac1";
        case STL_PART_AC2:   return "Ac2";
        case STL_PART_AC3:   return "Ac3";
        case STL_PART_AC4:   return "Ac4";
        case STL_PART_AC5:   return "Ac5";
        case STL_PART_AC6:   return "Ac6";
        default:             return "?";
    }
}

const char *stl_arrangement_name(stl_arrangement_t arr) {
    switch (arr) {
        case STL_ARR_INTRO:        return "Intro";
        case STL_ARR_ORIGINAL:     return "Original";
        case STL_ARR_VARIATION:    return "Variation";
        case STL_ARR_CODE3:        return "Variation2";
        case STL_ARR_FILL_TO_ORIG: return "Fill->Original";
        case STL_ARR_FILL_TO_VAR:  return "Fill->Variation";
        case STL_ARR_CODE6:        return "Fill->Variation2";
        case STL_ARR_ENDING:       return "Ending";
        default:                   return "?";
    }
}

const char *stl_chord_name(stl_chord_t chord) {
    switch (chord) {
        case STL_CHORD_MAJOR:   return "Major";
        case STL_CHORD_MINOR:   return "minor";
        case STL_CHORD_SEVENTH: return "7th";
        default:                return "?";
    }
}

int stl_tempo_bpm(uint16_t tempo_divisor) {
    if (tempo_divisor == 0) return 120; /* avoid division by zero */
    return (int)((500000u + tempo_divisor / 2u) / tempo_divisor); /* round to nearest */
}

/* ==================================================================== */
/* Dynamic array helpers                                                 */
/* ==================================================================== */

static void *grow(void *p, uint32_t *capacity, uint32_t count, uint32_t extra, size_t elem_size) {
    uint32_t needed = count + extra;
    uint32_t newcap;
    void *np;

    if (needed <= *capacity) return p;
    newcap = *capacity ? *capacity * 2 : 16;
    while (newcap < needed) newcap *= 2;

    np = realloc(p, (size_t)newcap * elem_size);
    if (!np) return NULL;
    *capacity = newcap;
    return np;
}

/* ==================================================================== */
/* stl_free                                                              */
/* ==================================================================== */

void stl_free(stl_file_t *stl) {
    uint32_t i;
    if (!stl) return;
    for (i = 0; i < stl->track_count; i++) {
        free(stl->tracks[i].ctrl_events);
        free(stl->tracks[i].notes);
        free(stl->tracks[i].acv_events);
    }
    free(stl->tracks);
    for (i = 0; i < stl->track_count2; i++) {
        free(stl->tracks2[i].ctrl_events);
        free(stl->tracks2[i].notes);
        free(stl->tracks2[i].acv_events);
    }
    free(stl->tracks2);
    free(stl);
}

/* ==================================================================== */
/* Parsing                                                                */
/* ==================================================================== */

/* Whether to also accept "EV"-magic containers (see has_known_magic()'s
   own comment) alongside the standard "G8" ones. Off by default - per the
   design, this keeps the
   ability to read them in the code, without actually reading them unless
   someone deliberately flips this on. */
#define STL_ACCEPT_NON_G8_MAGIC 1

/* The 2-byte magic at a container's own start (primary or second - see
   stl.h). Two values are known, "G8" and "EV", internally identical in
   every respect: header layout, the three tables, and
   sentinel-vs-special-record behaviour. "EV" is gated by
   STL_ACCEPT_NON_G8_MAGIC above. */
static int has_known_magic(const uint8_t *buf) {
    if (buf[0] == 'G' && buf[1] == '8') return 1;
    if (STL_ACCEPT_NON_G8_MAGIC && buf[0] == 'E' && buf[1] == 'V') return 1;
    return 0;
}

static uint16_t rd_u16le(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* A "special" (parameter/terminator) record has its high bit set on the
   2nd byte - see stl.h file-layout comment. */
static int is_special_record(const uint8_t *r) {
    return (r[1] & 0x80) != 0;
}

/* Decodes address-table index nr (0-383) into (part, arrangement, advanced,
   chord) per the formula in the stl.h file-layout comment. */
static void decode_slot_index(uint32_t nr, stl_part_t *part, stl_arrangement_t *arr,
                               int *advanced, stl_chord_t *chord) {
    uint32_t b = nr / 48;                 /* part: 0-7 */
    uint32_t within = nr - b * 48;        /* 0-47 */
    uint32_t m = within % 3;              /* chord type: 0-2 */
    uint32_t p = within / 3;              /* arrangement group: 0-15 */

    *part = (stl_part_t)b;
    *advanced = (p > 7);
    *arr = (stl_arrangement_t)(p & 7u);
    *chord = (stl_chord_t)m;
}

/* Decodes one entry of the offset-1594 declared-length table: the low
   byte is 2*bars-1 (a fixed 480-tick "bar", independent of the file's own
   time signature - see stl.h). Returns -1 if the low byte is even, i.e.
   doesn't decode to a whole number of bars this way. */
static int decode_declared_bars(uint16_t raw) {
    uint8_t lo = (uint8_t)(raw & 0xFFu);
    if ((lo & 1u) == 0u) return -1;
    return (lo + 1) / 2;
}

/* One in-progress or finished note, tracked by MIDI note number (0-127)
   while merging b4-bit-0x80 continuation chains - see stl.h. */
typedef struct {
    uint32_t onset_tick;
    uint32_t end_tick;
    uint8_t velocity;
    uint8_t flags;
    int active; /* still open, awaiting a possible further continuation */
} pending_note_t;

/* Appends one finished, merged note (in absolute-tick terms) to a growable
   list; delta-time-relative encoding and final ordering happen once the
   whole track has been walked - see parse_track(). */
typedef struct {
    uint32_t onset_tick;
    uint8_t note;
    uint8_t velocity;
    uint8_t flags;
    uint32_t gate;
} abs_note_t;

static int abs_note_cmp(const void *a, const void *b) {
    const abs_note_t *na = a, *nb = b;
    if (na->onset_tick != nb->onset_tick) return na->onset_tick < nb->onset_tick ? -1 : 1;
    return 0;
}

static int push_abs_note(abs_note_t **list, uint32_t *count, uint32_t *cap,
                          const pending_note_t *p, uint8_t note) {
    abs_note_t *np = grow(*list, cap, *count, 1, sizeof(abs_note_t));
    if (!np) return -1;
    *list = np;
    (*list)[*count].onset_tick = p->onset_tick;
    (*list)[*count].note = note;
    (*list)[*count].velocity = p->velocity;
    (*list)[*count].flags = p->flags;
    (*list)[*count].gate = p->end_tick - p->onset_tick;
    (*count)++;
    return 0;
}

/* A Control Change's controller number and a Program Change's program
   number both go out as a MIDI data byte, so bit 7 must be clear.  The
   record decoder clamps the CC *value* (r[5]) but hands r[4] through
   untouched, and some files do carry records whose r[4] has bit 7 set.
   The values seen there read as MIDI *status* bytes (0xBC = Control
   Change ch 12, 0xC3 = Program Change ch 3, 0xE5 = Pitch Bend ch 5 and
   so on), i.e. these records are almost certainly not the kind the b1
   dispatch took them for.
   Emitting them as a Control Change with a nonsense controller number
   would be wrong whatever they are, and masking bit 7 off would invent
   a controller change that is not in the file, so they are dropped
   here - at the point they are decoded, rather than silently further
   down in stl_finish_tracks() (see that function's own comment for the
   timing corruption that used to cause).  Pitch Bend already masks
   both its bytes, so it never reaches this. */
static int push_ctrl_event(stl_track_t *out, uint32_t tick, stl_ctrl_kind_t kind,
                            uint8_t data1, uint8_t data2) {
    uint32_t newcount;

    if (kind != STL_CTRL_PITCH_BEND && data1 > 0x7F) return 0;

    newcount = out->ctrl_count + 1;
    stl_ctrl_event_t *np = realloc(out->ctrl_events, (size_t)newcount * sizeof(stl_ctrl_event_t));
    if (!np) return -1;
    out->ctrl_events = np;
    out->ctrl_events[out->ctrl_count].tick = tick;
    out->ctrl_events[out->ctrl_count].kind = kind;
    out->ctrl_events[out->ctrl_count].data1 = data1;
    out->ctrl_events[out->ctrl_count].data2 = data2;
    out->ctrl_count = newcount;
    return 0;
}

static int push_acv_event(stl_track_t *out, uint32_t tick,
                           uint8_t b0, uint8_t b2,
                           uint8_t b3, uint8_t b4, uint8_t b5) {
    uint32_t newcount = out->acv_count + 1;
    stl_acv_event_t *np = realloc(out->acv_events, (size_t)newcount * sizeof(stl_acv_event_t));
    if (!np) return -1;
    out->acv_events = np;
    out->acv_events[out->acv_count].tick = tick;
    out->acv_events[out->acv_count].b0 = b0;
    out->acv_events[out->acv_count].b2 = b2;
    out->acv_events[out->acv_count].b3 = b3;
    out->acv_events[out->acv_count].b4 = b4;
    out->acv_events[out->acv_count].b5 = b5;
    out->acv_count = newcount;
    return 0;
}

/* Parses one track's records, from buf[start] for exactly `length` bytes
   (both taken directly from the address/length tables - see stl.h). Note
   records are merged as they're read: a b4-bit-0x80 "continuation" record
   extends the still-open note of the same pitch (see stl.h) rather than
   starting a new one. */
static stl_status_t parse_track(const uint8_t *buf, size_t len,
                                 uint32_t start, uint32_t length,
                                 stl_track_t *out) {
    uint32_t track_end = start + length;
    uint32_t pos = start;
    int have_tag = 0;
    uint32_t abs_tick = 0;
    pending_note_t pending[128];
    abs_note_t *merged = NULL;
    uint32_t merged_count = 0, merged_cap = 0;
    stl_status_t status = STL_OK;
    int done = 0;
    uint32_t i;

    out->file_offset = start;
    out->length = length;
    memset(pending, 0, sizeof(pending));

    while (!done && pos + STL_RECORD_SIZE <= track_end && pos + STL_RECORD_SIZE <= len) {
        const uint8_t *r = buf + pos;
        pos += STL_RECORD_SIZE;

        if (r[1] == STL_END_MARKER) {
            done = 1; /* terminator: its other fields are not reliable, ignore them */
            break;
        }

        if (!have_tag) {
            out->tag = r[2];
            have_tag = 1;
        }

        /* A record's delta is NOT "ticks since the previous event": it's
           "ticks the PREVIOUS event/filler holds before THIS record's own
           payload takes effect". So a record must be attributed at the
           CURRENT abs_tick (accumulated from everything before it), and
           only AFTERWARDS does its own delta advance the clock for
           whatever comes next - including a 0x80 filler chain, which
           carries no payload of its own but still advances abs_tick the
           same way. Getting this ordering backwards desyncs every
           event after the first gap of 255+ ticks - see stl.h. */
        if (is_special_record(r)) {
            uint8_t b1 = r[1];
            int ok = 1;

            if (b1 == STL_B1_PROGRAM_CHANGE) {
                ok = !push_ctrl_event(out, abs_tick, STL_CTRL_PROGRAM_CHANGE, r[4], 0);
            } else if (b1 == STL_B1_CONTROL_CHANGE) {
                ok = !push_ctrl_event(out, abs_tick, STL_CTRL_CONTROL_CHANGE,
                                       r[4], (uint8_t)(r[5] > 0x7F ? 0x7F : r[5]));
            } else if (b1 == STL_B1_PITCH_BEND) {
                ok = !push_ctrl_event(out, abs_tick, STL_CTRL_PITCH_BEND,
                                       (uint8_t)(r[4] & 0x7F), (uint8_t)(r[5] & 0x7F));
            } else if (b1 == STL_B1_ACV) {
                /* Not converted to a MIDI event (payload undecoded - see
                   stl.h), but recorded as-is since it's a real, named event
                   type, not filler like the 0x80/NRPN cases below. */
                ok = !push_acv_event(out, abs_tick, r[0], r[2], r[3], r[4], r[5]);
            } else if (b1 == STL_B1_NRPN || b1 == STL_B1_NOOP_1) {
                /* recognized but not converted to any output event - see stl.h */
            } else {
                /* Not an observed b1 value: fall back to the
                   pre-exhaustive-cataloging heuristic rather than error. */
                if (r[3] == 3) {
                    ok = !push_ctrl_event(out, abs_tick, STL_CTRL_PROGRAM_CHANGE, r[4], 0);
                } else {
                    ok = !push_ctrl_event(out, abs_tick, STL_CTRL_CONTROL_CHANGE,
                                           r[4], (uint8_t)(r[5] > 0x7F ? 0x7F : r[5]));
                }
            }
            if (!ok) { status = STL_ERR_MEMORY; goto cleanup; }
        } else {
            uint8_t note = r[1];
            uint8_t gate = r[5];

            /* Whether THIS record's own b4 bit 0x80 is set turns out not
               to matter for merging (it's redundant with gate==255 - see
               stl.h): what matters is whether this pitch already has an
               open chain. If so, this record - whatever its own fields -
               extends (gate==255) or closes (gate!=255) that SAME chain,
               using the ORIGINAL head's onset/velocity; its own b3/b4 are
               not meaningful and are ignored. Otherwise it starts a new
               note. */
            if (pending[note].active) {
                pending[note].end_tick = abs_tick + gate;
                if (gate != 255) {
                    if (push_abs_note(&merged, &merged_count, &merged_cap, &pending[note], note)) {
                        status = STL_ERR_MEMORY; goto cleanup;
                    }
                    pending[note].active = 0;
                }
            } else {
                pending[note].onset_tick = abs_tick;
                pending[note].velocity = (uint8_t)(r[3] > 0x7F ? 0x7F : r[3]);
                pending[note].flags = (uint8_t)(r[4] & 0x7F);
                pending[note].end_tick = abs_tick + gate;
                pending[note].active = (gate == 255);
                if (gate != 255) {
                    if (push_abs_note(&merged, &merged_count, &merged_cap, &pending[note], note)) {
                        status = STL_ERR_MEMORY; goto cleanup;
                    }
                }
            }
        }

        /* Advance the clock AFTER attribution, for whatever record (event
           or filler) comes next - see the ordering comment above. */
        abs_tick += r[0];
    }

    /* Flush any notes still open at the end of the track (an unterminated
       continuation chain - unusual, but handled safely). */
    for (i = 0; i < 128; i++) {
        if (pending[i].active) {
            if (push_abs_note(&merged, &merged_count, &merged_cap, &pending[i], (uint8_t)i)) {
                status = STL_ERR_MEMORY; goto cleanup;
            }
        }
    }

    qsort(merged, merged_count, sizeof(abs_note_t), abs_note_cmp);

    for (i = 0; i < merged_count; i++) {
        stl_note_t note;
        stl_note_t *np;
        uint32_t newcount = out->note_count + 1;

        note.tick = merged[i].onset_tick;
        note.note = merged[i].note;
        note.velocity = merged[i].velocity;
        note.gate = merged[i].gate;
        note.flags = merged[i].flags;

        np = realloc(out->notes, (size_t)newcount * sizeof(stl_note_t));
        if (!np) { status = STL_ERR_MEMORY; goto cleanup; }
        out->notes = np;
        out->notes[out->note_count] = note;
        out->note_count = newcount;
    }

cleanup:
    free(merged);
    return status; /* running off track_end without a 0x8F is tolerated, per stl.h caveats */
}

/* Parses the 384-slot address/declared-length/length tables and every
   track they reference, all relative to `buf`/`len` (the caller's own
   base - may be offset into a larger buffer, for the second-container
   case below). Does NOT touch the header fields (name/tempo/time-sig):
   those are only read once, from the primary container, since a second
   container (see stl.h) is a byte-for-byte repeat of them. */
static stl_status_t parse_container_slots(const uint8_t *buf, size_t len,
                                           stl_slot_t slots_out[STL_NUM_SLOTS],
                                           stl_track_t **tracks_out, uint32_t *track_count_out) {
    stl_status_t status = STL_OK;
    uint32_t nr, i;
    stl_track_t *tracks = NULL;
    uint32_t track_count = 0;

    for (nr = 0; nr < STL_NUM_SLOTS; nr++) {
        uint32_t addr = rd_u32le(buf + STL_ADDR_TABLE_OFFSET + 4u * nr);
        uint16_t tlen = rd_u16le(buf + STL_LEN_TABLE_OFFSET + 2u * nr);
        uint16_t declen_raw = rd_u16le(buf + STL_DECLARED_LEN_TABLE_OFFSET + 2u * nr);
        stl_slot_t *slot = &slots_out[nr];

        decode_slot_index(nr, &slot->part, &slot->arrangement, &slot->advanced, &slot->chord);
        slot->declared_bars = decode_declared_bars(declen_raw);

        /* "Unused slot" is ultimately defined by is_special_record(), not
           by matching one of the known STL_IS_SENTINEL() constants - those
           are just every such junk value this project has happened to see
           reused across many files from the same export tool/era. An
           address that resolves to neither a known sentinel NOR a valid
           special record (out of bounds entirely, or in-bounds but
           pointing at filler/garbage bytes) is treated the same way: this
           slot has nothing usable, skip it, rather than failing the whole
           file. Export tools write many different, non-constant junk
           address values for an unused slot, so no whitelist of known
           values can be relied on. A file holding a genuinely corrupt
           slot therefore loads with that one slot skipped, rather than
           failing outright. */
        if (STL_IS_SENTINEL(addr) ||
            (size_t)addr + STL_RECORD_SIZE > len || !is_special_record(buf + addr)) {
            slot->track_index = -1;
            continue;
        }

        /* De-duplicate: several slots commonly share one physical track. */
        slot->track_index = -1;
        for (i = 0; i < track_count; i++) {
            if (tracks[i].file_offset == addr) { slot->track_index = (int)i; break; }
        }

        if (slot->track_index < 0) {
            stl_track_t *np;
            uint32_t newcount = track_count + 1;

            np = realloc(tracks, (size_t)newcount * sizeof(stl_track_t));
            if (!np) { status = STL_ERR_MEMORY; goto fail; }
            tracks = np;
            memset(&tracks[track_count], 0, sizeof(stl_track_t));

            tracks[track_count].part = slot->part;
            tracks[track_count].arrangement = slot->arrangement;
            tracks[track_count].advanced = slot->advanced;
            tracks[track_count].chord = slot->chord;
            tracks[track_count].declared_bars = slot->declared_bars;

            status = parse_track(buf, len, addr, tlen, &tracks[track_count]);
            if (status != STL_OK) goto fail;

            slot->track_index = (int)track_count;
            track_count = newcount;
        }
    }

    *tracks_out = tracks;
    *track_count_out = track_count;
    return STL_OK;

fail:
    for (i = 0; i < track_count; i++) {
        free(tracks[i].ctrl_events);
        free(tracks[i].notes);
        free(tracks[i].acv_events);
    }
    free(tracks);
    return status;
}

/* The highest (file_offset + length) among all of a container's tracks -
   where a second container (see stl.h) begins, if one is present right
   after the primary container's last referenced byte. */
static uint32_t container_coverage_end(const stl_track_t *tracks, uint32_t track_count) {
    uint32_t end = 0, i;
    for (i = 0; i < track_count; i++) {
        uint32_t track_end = tracks[i].file_offset + tracks[i].length;
        if (track_end > end) end = track_end;
    }
    return end;
}

stl_file_t *stl_load_memory(const uint8_t *buf, size_t len, stl_status_t *out_status) {
    stl_file_t *stl = NULL;
    stl_status_t status = STL_OK;
    uint32_t i;

    if (!buf || len < STL_TABLES_END || !has_known_magic(buf)) {
        status = STL_ERR_FORMAT;
        goto done;
    }

    stl = calloc(1, sizeof(*stl));
    if (!stl) { status = STL_ERR_MEMORY; goto done; }

    {
        size_t namelen = 0;
        while (namelen < 18 && buf[namelen] != ' ' && buf[namelen] != '\0') namelen++;
        memcpy(stl->name, buf, namelen);
        stl->name[namelen] = '\0';
    }
    stl->header_field_18 = buf[18];
    stl->header_field_19 = buf[19];
    /* Big-endian, NOT the little-endian convention used elsewhere in this
       file - see the offset-20..21 file layout comment in stl.h. */
    stl->tempo_divisor = (uint16_t)(((uint16_t)buf[20] << 8) | buf[21]);
    for (i = 0; i < STL_NUM_TIMESIG; i++) {
        stl->time_sig_num[i] = buf[24 + i * 2];
        stl->time_sig_den_pow2[i] = buf[24 + i * 2 + 1];
    }

    status = parse_container_slots(buf, len, stl->slots, &stl->tracks, &stl->track_count);
    if (status != STL_OK) goto done;

    /* Check for a second container immediately following the primary
       one's last referenced byte - see stl.h. A mismatch here (wrong
       magic, or the tables/tracks inside don't parse cleanly) is NOT a
       load error: it just means this file has no second container, since
       this check's whole premise is less certain than the primary
       format's. */
    {
        uint32_t second_base = container_coverage_end(stl->tracks, stl->track_count);
        size_t second_len = (second_base <= len) ? (len - second_base) : 0;

        if (second_len >= STL_TABLES_END && has_known_magic(buf + second_base)) {
            stl_track_t *tracks2 = NULL;
            uint32_t track_count2 = 0;
            stl_status_t st2 = parse_container_slots(buf + second_base, second_len,
                                                      stl->slots2, &tracks2, &track_count2);
            if (st2 == STL_OK) {
                stl->tracks2 = tracks2;
                stl->track_count2 = track_count2;
                stl->has_variation2 = 1;
            }
            /* else: leave has_variation2 at its calloc'd 0 - tracks2/
               track_count2 from the failed attempt were already freed
               inside parse_container_slots(). */
        }
    }

done:
    if (out_status) *out_status = status;
    if (status != STL_OK && stl) { stl_free(stl); stl = NULL; }
    return stl;
}

stl_file_t *stl_load_file(const char *path, stl_status_t *out_status) {
    FILE *f;
    long size;
    uint8_t *buf;
    size_t rd;
    stl_file_t *stl;

    f = fopen(path, "rb");
    if (!f) { if (out_status) *out_status = STL_ERR_IO; return NULL; }

    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        if (out_status) *out_status = STL_ERR_IO;
        return NULL;
    }

    buf = size > 0 ? malloc((size_t)size) : NULL;
    if (size > 0 && !buf) {
        fclose(f);
        if (out_status) *out_status = STL_ERR_MEMORY;
        return NULL;
    }

    rd = size > 0 ? fread(buf, 1, (size_t)size, f) : 0;
    fclose(f);
    if (rd != (size_t)size) {
        free(buf);
        if (out_status) *out_status = STL_ERR_IO;
        return NULL;
    }

    stl = stl_load_memory(buf, (size_t)size, out_status);
    free(buf);
    return stl;
}

/* ==================================================================== */
/* Conversion to smf_t                                                    */
/* ==================================================================== */

#define STL_PPQN 120u

/* One "bar" for timeline placement is a fixed 480-tick unit (4 beats at
   STL_PPQN), matching the declared-length table's own unit - see the
   offset-1594 file layout comment in stl.h. This is NOT the file's own
   real musical bar length when its time signature isn't 4/4-equivalent -
   it's a format-level constant, and it is what the declared-length
   table and the segment-boundary maths use regardless of the file's own
   time signature, so every place that
   reconstructs the FILE's OWN content (declared_bars decoding, segment
   lengths, bar-by-bar fills) must keep using this fixed constant, never
   stl_real_bar_ticks() below. */
#define STL_BAR_TICKS 480u

/* The file's own REAL musical bar length, from its own declared time
   signature - same formula as sty.c's sty_ticks_per_bar(), just reading
   stl_file_t's fixed-size time_sig_num[0]/time_sig_den_pow2[0] pair
   instead of sty_file_t's variable-length one. Used ONLY by
   PAD_LEADING_BLANK_BAR's own lead-in amount (see that macro's own
   comment) - unlike STL_BAR_TICKS above, this feature is a NEW,
   added one-bar silence lead-in, not a reconstruction of anything
   the original file format itself stores, so "one bar" here means one
   real musical measure a listener would count (360 ticks for 3/4 or
   6/8, not STL_BAR_TICKS' fixed 480) - by design
   correction: using the fixed 480-tick unit here was
   an oversight that gave a 1.33-bar-long lead-in for a 3/4 file instead
   of a clean one-bar count-in. */
static uint32_t stl_real_bar_ticks(const stl_file_t *stl) {
    uint32_t numerator = stl->time_sig_num[0] ? stl->time_sig_num[0] : 4u;
    uint32_t den_pow2 = stl->time_sig_den_pow2[0];
    uint32_t ticks_per_beat = (STL_PPQN * 4u) >> den_pow2;
    uint32_t bar = ticks_per_beat * numerator;
    return bar > 0 ? bar : STL_BAR_TICKS;
}

/* Tolerance for SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT/
   SRA1_SEGMENT_LENGTH_FROM_REAL_CONTENT's own "round a segment's real
   content end up to the next whole real bar" computation (see
   real_bars_from_content_end() below): a segment whose real content
   overruns its own current bar by FEWER than this many ticks is treated
   as fitting within that bar (not rounded up to an extra one). A part
   whose content ends a couple of ticks past a bar line - a note's gate
   recorded slightly long, say - would otherwise gain a whole spurious
   bar of near-total silence. 10 ticks (at 120 PPQN, under 1/12 of a
   quarter note) is small enough to still catch any genuine multi-beat
   overrun. */
#define SRA_REAL_BAR_ROUNDUP_THRESHOLD_TICKS 10u

/* Converts a segment's real content end tick (see compute_segment_real_end())
   into a real-bar count: 1 if there's no content at all (0 is never a
   valid bar count - nothing to advance by), otherwise the number of
   whole real_bar_ticks already covered, plus one more ONLY if what's
   left over is at least SRA_REAL_BAR_ROUNDUP_THRESHOLD_TICKS (not just
   "greater than zero", unlike a plain ceiling) - see that macro's own
   comment for why. Shared by every caller of this "how many real bars
   does this content need" question - emit_one_segment() (--sra 0),
   emit_one_segment_sra1() (--sra 1 non-Main), and stl_sra1_slot_bars()
   (the FF 7F/Text metadata, both kind 0 and kind 1) - so the tolerance
   can never drift between what's actually emitted and what the
   metadata reports. */
static uint32_t real_bars_from_content_end(uint32_t content_end, uint32_t real_bar_ticks) {
    uint32_t whole_bars, remainder;
    if (content_end == 0) return 1;
    whole_bars = content_end / real_bar_ticks;
    remainder = content_end % real_bar_ticks;
    if (remainder >= SRA_REAL_BAR_ROUNDUP_THRESHOLD_TICKS) whole_bars++;
    return whole_bars > 0 ? whole_bars : 1;
}

/* EXPERIMENTAL switch -
   no --sra flag/--sra 0 ONLY (emit_container_segments(), which no --sra
   flag/stl_to_smf() and --sra 0/stl_to_smf_sra() share): whether a
   segment's own length (how far *current_tick advances before the next
   segment starts) is computed from where this segment's REAL note/
   ctrl-event content actually ends, rounded UP to the next whole real
   bar (stl_real_bar_ticks(), not STL_BAR_TICKS) - when 1 - instead of
   from compute_segment_bars()'s existing declared_bars-based value -
   when 0, the original/unmodified behavior. This exists
   specifically to eliminate the "extra beats after FillIn/Ending" drift
   seen in some styles, WITHOUT touching compute_segment_bars() itself (still used,
   unchanged, by --sra 1's emit_container_segments_sra1()/
   stl_sra1_check()/stl_sra1_write_metadata() - this switch's own scope
   is deliberately narrower by design request to observe
   the --sra 0 result first before deciding whether to extend it to
   --sra 1 too). Defaults to 1 (use the new real-content-based length). */
#define SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT 1

/* EXPERIMENTAL switch extending
   SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT's same idea to --sra 1/2 - see
   that macro's own comment for the shared rationale (real content end,
   rounded UP to a whole real bar, instead of declared_bars). Scoped to
   NON-MAIN segments only (Intro/Fill->Variation/Fill->Original/Ending) -
   Main segments (Original/Variation) keep their existing
   declared_bars-based main_lcm folding/note-repeat mechanism completely
   unchanged (a separate, deliberate, already-established feature this
   switch does not touch). By design, when 1
   this ALSO changes the "每小節開頭補值" fill mechanism's own bar grid
   for these non-Main segments from STL_BAR_TICKS to the real bar unit
   (see emit_part_bars_sra1_realbar()), so fills land on real downbeats
   too, not just the segment-to-segment gap - unlike
   SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT, which only ever touches the
   external gap (native/--sra 0 has no per-bar fill mechanism at all to
   begin with). Defaults to 1. */
#define SRA1_SEGMENT_LENGTH_FROM_REAL_CONTENT 1

/* Drums always gets channel 10 (index 9, verified: STL_PART_DRUMS is a
   distinct, reliably-identified part - see stl.h). Every other part gets
   a fixed, distinct channel; parts never collide since there are only
   8 of them and channel 9 is skipped. */
static uint8_t channel_for_part(stl_part_t part) {
    if (part == STL_PART_DRUMS) return 9;
    return (uint8_t)(part - STL_PART_BASS); /* bass=0, ac1=1, ..., ac6=6 */
}

/* SRA stage 1's own channel assignment - used ONLY by
   emit_container_segments_sra1()/stl_to_smf_sra1(). Stage 0
   (emit_container_segments()/stl_to_smf()/stl_to_smf_sra()) keeps using
   channel_for_part() above, unchanged. User-specified (1-based MIDI
   channel numbers): Drums=10, Bass=2, Ac1-4=5-8, Ac5-6=12-13. */
static uint8_t channel_for_part_sra1(stl_part_t part) {
    switch (part) {
        case STL_PART_DRUMS: return 9;
        case STL_PART_BASS:  return 1;
        case STL_PART_AC1:   return 4;
        case STL_PART_AC2:   return 5;
        case STL_PART_AC3:   return 6;
        case STL_PART_AC4:   return 7;
        case STL_PART_AC5:   return 11;
        case STL_PART_AC6:   return 12;
        default:             return 0;
    }
}

/* SRA stage 1's "每小節開頭補值" switches - conceptually shared with
   sty.c's identically-named/valued copy of these same three macros: every bar of
   --sra 1 output gets a Bank Select(CC#0/CC#32)+Program Change refresh
   reflecting that part's currently-tracked patch state (if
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

/* Switches, STL/STY common names/values: every bar of --sra 1
   output also gets a Control Change #7 (Volume) refresh (if
   SRA1_REFRESH_VOLUME_PER_BAR) and/or a Control Change #10 (Pan) refresh
   (if SRA1_REFRESH_PAN_PER_BAR), reflecting that part's currently-
   tracked value - same "每小節開頭補值" shape as SRA1_REFRESH_PATCH_PER_BAR
   above (skipped if a real CC7/CC10 event already sits at that bar's own
   head tick). The one deliberate difference from SRA1_REFRESH_PATCH_PER_BAR:
   a part that has NEVER had a real CC7/CC10 event at all does NOT skip
   the fill - it starts from the General MIDI-standard default instead
   (Volume=100, Pan=64 - the conventional center of 0-127, same "no exact
   middle but this is the agreed-upon one" reasoning as Pitch Bend's 8192
   center), so every bar always carries an explicit, well-defined value.
   Both default to 1 (always fill). These two names/values must stay
   identical in both files - see SRA1_REFRESH_PATCH_PER_BAR's comment. */
#define SRA1_REFRESH_VOLUME_PER_BAR 1
#define SRA1_REFRESH_PAN_PER_BAR    1

/* Switch, STL/STY common name/value: same "每小節開頭補值" shape as
   SRA1_REFRESH_VOLUME_PER_BAR/SRA1_REFRESH_PAN_PER_BAR above, this time
   for Control Change #11 (Expression) - a part that has never had a real
   CC11 event at all starts from the General MIDI-standard default 127
   (Expression's default is "fully open", unlike Volume/Pan's 100/64 -
   Expression is meant as a SECONDARY, performance-time volume multiplier
   on top of Channel Volume, so its neutral/do-nothing state is "wide
   open", not "half"). Unlike CC7/CC10, which are overwhelmingly
   static, CC11 is commonly used for continuous
   swells/ramps - but that doesn't make this fill unsafe: it only ever
   inserts a value at a bar head that has NO real CC11 event of its own,
   never overwrites or removes a real one, so an in-progress ramp's own
   events are completely untouched; the fill only ever (re)asserts
   "whatever the last real value was" into an otherwise-silent bar,
   exactly like SRA1_REFRESH_VOLUME_PER_BAR/SRA1_REFRESH_PAN_PER_BAR do.
   Defaults to 1 (always fill). */
#define SRA1_REFRESH_EXPRESSION_PER_BAR 1

/* Switch, STL/STY common
   name/value: whether every bar of --sra 1 output also gets a "GCV"
   (General Chord Voicing) marker - a Control Change on that bar's own
   output channel, controller MIDI_CC_SRA_GCV, value 0 = off / 127 = on
   (see sra1_push_gcv() for why it has to carry a channel)
   - unconditional,
   every bar, every part/channel that has content in that segment, never
   skipped (unlike SRA1_REFRESH_PATCH_PER_BAR etc. above, which skip a
   bar already covered by a real event - a source file has no GCV of its
   own to carry, so there is nothing to skip for).  Note this is a
   statement about the CONCEPT, not about the controller number: source
   data that happens to use the same CC number would still be
   indistinguishable on the wire, which is exactly why
   MIDI_CC_SRA_GCV moved off 102 (see its own comment).
   Defaults to 1 (always include). For .STL, the state is this part's
   own `acv_count > 0` (see emit_part_bars_sra1()) - constant for a given
   track's whole span (ACV never changes mid-track).  .STY has no
   native ACV-equivalent concept at all, so
   it derives its own state from CASM's Retrigger Rule instead: on when
   the output channel's CASM entry has RTR == 01H ("Pitch shift") or 02H
   ("Pitch shift to root"), off otherwise - this replaced an earlier
   fixed "on for the Pad channel (output channel 6) only" rule entirely.
   See sty.c's own copy of this macro for the full reasoning. */
#define SRA1_INCLUDE_GCV_PER_BAR 1

/* Switch, conceptually
   shared with sty.c's identically-named copy of this same macro: there,
   it decides whether a "manual channel" (source MIDI channel 0-7 - the
   8 channels a GM-style instrument reserves for the performer's own
   manual play, as opposed to the 8 accompaniment channels 8-15) event
   gets copied into the output .mid at all - see sty.c's own comment for
   the channel-collision problem this solves. .STL has NO analogous
   concept: its format only ever stores the 8 named accompaniment parts
   (Bass/Ac1-6/Drums), never any extra "manual channel" data, so there is
   nothing here for this macro to gate - it exists in this file only so
   the name/value stays identical across both files, matching this
   project's existing convention for the shared SRA1_* switches above. */
#define CONVERT_MANUAL_CHANNEL_EVENTS 0

/* Switch, STL/STY common
   name/value: whether the output .mid gets one whole blank bar of
   silence prepended at the very start, with every segment/marker/note/
   Program Change/Control Change - everything emit_container_segments_sra1()
   (STL) or sty_emit_order_filled() (STY) produce - pushed back by
   exactly one bar to make room. Defaults to 1 (always pad, when this
   macro's own scope applies at all). Deliberately NOT the same kind of
   thing as SRA1_REFRESH_PATCH_PER_BAR/CONVERT_MANUAL_CHANNEL_EVENTS
   above (this one is unconditional - it is NOT an attempt to detect or
   "fix" a pickup/anacrusis bar).

   By design, this is --sra 1/2 ONLY
   (stl_to_smf_sra1()/sty_to_smf_sra1()) - stl_to_smf()/stl_to_smf_sra()
   (no --sra flag, --sra 0, sharing stl_to_smf_impl()) and
   sty_to_smf()/sty_to_smf_sra() (no --sra flag, --sra 0, sharing
   sty_to_smf_ordered()) never pad, regardless of this macro's value. By design (from when this was still
   universal), Tempo/Time Signature (and, in .STL's case, the
   track-name meta - see stl_build_header()) stay at tick 0 so the
   padded bar still plays at the correct tempo/time signature; only the
   real content shifts - achieved by simply starting current_tick/
   last_marker_tick at one real bar's worth of ticks instead of 0 (STL -
   stl_real_bar_ticks(), NOT STL_BAR_TICKS, see that function's own
   comment for why) or adding one real bar's worth of ticks
   (sty_ticks_per_bar()) to *current_tick right after sty_build_header()
   returns (STY) - everything downstream already places events relative
   to current_tick, so nothing else needs to change. */
#define PAD_LEADING_BLANK_BAR 1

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
   110 rather than 102: some source files carry controller 102 of their
   own, which would be indistinguishable from the per-bar GCV marker on
   the wire.
   NOT shared with sty.c's identical define, by design - each converter
   keeps its own copy, like the MIDI_CC_* defines above. */
#define MIDI_CC_SRA_GCV         110u
#define MIDI_CC_SRA_GCV_OFF       0u
#define MIDI_CC_SRA_GCV_HOLD     64u
#define MIDI_CC_SRA_GCV_ON      127u

/* Sustained-tone chord-transition mode emitted when ACV is present:
   MIDI_CC_SRA_GCV_ON (127 = retrigger) or MIDI_CC_SRA_GCV_HOLD (64 = hold). */
#define STL_SUSTAIN_TRANSITION_MODE  MIDI_CC_SRA_GCV_ON

/* Inverse of decode_slot_index(): the address-table index for a given
   (part, arrangement, advanced, chord) combination. */
static uint32_t encode_slot_index(stl_part_t part, stl_arrangement_t arr, int advanced, stl_chord_t chord) {
    uint32_t p = (uint32_t)arr + (advanced ? 8u : 0u);
    return (uint32_t)part * 48u + p * 3u + (uint32_t)chord;
}

/* How many ticks of NOTE content this track actually contains (last
   note's onset + its own gate) - used as a fallback when declared_bars
   couldn't be decoded (see stl.h). */
static uint32_t track_span_ticks(const stl_track_t *t) {
    uint32_t max_span = 0, i;
    for (i = 0; i < t->note_count; i++) {
        uint32_t span = t->notes[i].tick + t->notes[i].gate;
        if (span > max_span) max_span = span;
    }
    return max_span;
}

/* How many whole STL_BAR_TICKS bars this track occupies: the declared
   length when available, else the actual note content rounded up. */
static uint32_t track_bars(const stl_track_t *t) {
    uint32_t bars;
    if (t->declared_bars > 0) return (uint32_t)t->declared_bars;
    bars = (track_span_ticks(t) + STL_BAR_TICKS - 1) / STL_BAR_TICKS;
    return bars > 0 ? bars : 1;
}

/* This ONE track's own real bar count, in real_bar_ticks units - the
   per-part analogue of compute_segment_real_end()'s cross-part max,
   used by Main's LCM folding below so both the LCM itself and the
   per-part "does this part's content tile cleanly" check (see
   stl_sra1_check()) are expressed in the same real-bar unit the actual
   repeat grid now steps in (emit_part_bars_sra1() - see its own
   comment for why STL_BAR_TICKS was never the right unit for this).

   4/4-equivalent files (real_bar_ticks == STL_BAR_TICKS, the common
   case) defer to track_bars() - i.e. trust declared_bars exactly as
   every OTHER segment type already does - instead of deriving from real
   content. Deriving from real content unconditionally makes all-4/4
   files fail stl_sra1_check()'s divisibility rule, because a part's
   real content routinely tapers off a little before its own
   declared_bars allotment ends - normal, since content fits within the
   declared length rather than filling it exactly - and two parts that
   both honestly declared the SAME bar count can easily measure as
   two DIFFERENT real-content bar counts that don't divide evenly. That
   regression has nothing to do with the 480-vs-real-bar unit mismatch
   this function exists to fix in the first place - for 4/4-equivalent
   files there IS no such mismatch (480 % real_bar_ticks == 0 already),
   so there's no reason to stop trusting declared_bars there at all.
   Only for genuinely non-4/4 files (where declared_bars's 480-tick unit
   can't be trusted to mean anything in real-bar terms - the whole
   reason this function exists) does it fall back to real content. */
static uint32_t track_real_bars(const stl_track_t *t, uint32_t real_bar_ticks) {
    uint32_t end = 0, i;
    if (real_bar_ticks == STL_BAR_TICKS) return track_bars(t);
    for (i = 0; i < t->note_count; i++) {
        uint32_t e = t->notes[i].tick + t->notes[i].gate;
        if (e > end) end = e;
    }
    for (i = 0; i < t->ctrl_count; i++) {
        if (t->ctrl_events[i].tick > end) end = t->ctrl_events[i].tick;
    }
    return real_bars_from_content_end(end, real_bar_ticks);
}

/* A single flat, sortable MIDI channel-voice event, tagged with an
   absolute tick and a same-tick ordering tiebreak (lower sorts first):
   Program Change / Control Change before Note Off before Note On, so a
   new segment's setup always lands before its notes even when they share
   a tick, and a lingering note-off from one segment can't clip a note-on
   that starts a new one at the exact same tick.

   This is also what enforces the rule: Bank Select (CC#0/CC#32) + Program Change must
   never land after a same-tick Note On in the output. Any future change
   to how events get pushed into part_ev[] must keep going through this
   same tiebreak/qsort path - don't bypass it with something that writes
   events out in raw push order. */
/* Every event pushed here is a MIDI channel-voice event, written via
   smf_track_add_midi().  There used to be a parallel meta-event shape
   (is_meta/meta_type/meta_data/meta_len, written via
   smf_track_add_meta()); GCV was its only user and became a Control
   Change, so the whole meta path was removed.  The meta events this
   converter still emits - track name, markers, tempo, time signature -
   are added to the track directly, not through here. */
typedef struct {
    uint32_t tick;
    int tiebreak;
    uint8_t status; /* full status byte including channel */
    uint8_t data1;
    uint8_t data2;
} raw_event_t;

static int raw_event_cmp(const void *a, const void *b) {
    const raw_event_t *ea = a, *eb = b;
    if (ea->tick != eb->tick) return ea->tick < eb->tick ? -1 : 1;
    if (ea->tiebreak != eb->tiebreak) return ea->tiebreak < eb->tiebreak ? -1 : 1;
    return 0;
}

typedef struct {
    raw_event_t *events;
    uint32_t count;
    uint32_t cap;
} part_events_t;

static int part_events_push(part_events_t *pe, uint32_t tick, int tiebreak,
                             uint8_t status, uint8_t data1, uint8_t data2) {
    raw_event_t *np = grow(pe->events, &pe->cap, pe->count, 1, sizeof(raw_event_t));
    if (!np) return -1;
    pe->events = np;
    pe->events[pe->count].tick = tick;
    pe->events[pe->count].tiebreak = tiebreak;
    pe->events[pe->count].status = status;
    pe->events[pe->count].data1 = data1;
    pe->events[pe->count].data2 = data2;
    pe->count++;
    return 0;
}

/* The linear playback order this library reconstructs a style into: every
   (arrangement, basic/advanced, chord) combination that has any real data
   in any part, placed back to back in this fixed order. This is the
   order Roland's own "Style Converter" tool documents as how the source
   SMF material is authored/stored - "INTRO, ORIGINAL, FILL IN to
   VARIATION, VARIATION, FILL IN to ORIGINAL, ENDING" - NOT the
   arrangement_code numeric order (0,1,2,4,5,7), which has the two Fill
   sections swapped. Arrangement codes 3 and 6 (Variation2 / Fill->
   Variation2 - see stl.h) are omitted: where they carry data at all it
   is an exact duplicate of Variation / Fill->Variation respectively, so
   including them would only repeat content already played - not that
   they are reliably empty. */
static const stl_arrangement_t STL_ARRANGEMENT_ORDER[] = {
    STL_ARR_INTRO, STL_ARR_ORIGINAL, STL_ARR_FILL_TO_VAR,
    STL_ARR_VARIATION, STL_ARR_FILL_TO_ORIG, STL_ARR_ENDING
};
#define STL_ARRANGEMENT_ORDER_COUNT \
    (sizeof(STL_ARRANGEMENT_ORDER) / sizeof(STL_ARRANGEMENT_ORDER[0]))
static const stl_chord_t STL_CHORD_ORDER[] = {
    STL_CHORD_MAJOR, STL_CHORD_MINOR, STL_CHORD_SEVENTH
};
#define STL_CHORD_ORDER_COUNT (sizeof(STL_CHORD_ORDER) / sizeof(STL_CHORD_ORDER[0]))

/* Emits one container's worth of segments (every (basic/advanced, chord,
   arrangement) combination with any real data in any part) into
   meta_track/part_ev, continuing on from the current_tick and
   last_marker_tick values pointed to by current_tick/last_marker_tick,
   and leaving them updated for whatever is emitted next - either nothing
   more, or a second container's own call to this same function (see
   stl.h: a "second container" is a byte-for-byte-identical-shaped,
   independently addressed 384-slot structure spreading 2 more of a
   4-variation style's variations across the same basic/advanced axis).
   container_suffix is appended to every segment marker and is also
   folded into part_program's dedup check being reset to "unknown" at the
   start of this call (a fresh container may start a part on a different
   program without an explicit Program Change, since real hardware resets
   per-part defaults at certain boundaries - see stl.h/sty.h's analogous
   replay_setup() rationale) - empty string for the primary container,
   non-empty (e.g. " [2]") for a second one, so the two are visually
   distinguishable in any sequencer without this library claiming a
   specific variation number it cannot determine (see stl.h). */
/* The bar count a given (arrangement, advanced, chord) segment occupies -
   the longest declared_bars among the parts that have any data for it
   (see track_bars) - and whether any part has data for it at all. Shared
   by emit_container_segments() and the SRA stage 1 code below so the
   "segment length" computation can't drift between the two. */
static uint32_t compute_segment_bars(const stl_slot_t *slots, const stl_track_t *tracks,
                                      stl_arrangement_t arr, int advanced, stl_chord_t chord,
                                      int *any_content) {
    uint32_t pi, segment_bars = 0;
    *any_content = 0;
    for (pi = 0; pi < STL_NUM_PARTS; pi++) {
        uint32_t nr = encode_slot_index((stl_part_t)pi, arr, advanced, chord);
        int track_index = slots[nr].track_index;
        uint32_t bars;
        if (track_index < 0) continue;
        *any_content = 1;
        bars = track_bars(&tracks[track_index]);
        if (bars > segment_bars) segment_bars = bars;
    }
    return segment_bars;
}

/* SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT's own measurement: the LAST tick
   (relative to this segment's own start) any contributing part's real
   note (onset+gate) or ctrl event actually reaches - independent of any
   part's own declared_bars, which compute_segment_bars() above uses
   instead and continues to be the only thing --sra 1 ever looks at.
   Returns 0 if no part has any real content (not expected to be called
   at all then - emit_container_segments() already skips a segment with
   !any_content before reaching this). */
static uint32_t compute_segment_real_end(const stl_slot_t *slots, const stl_track_t *tracks,
                                          stl_arrangement_t arr, int advanced, stl_chord_t chord) {
    uint32_t pi, end = 0;
    for (pi = 0; pi < STL_NUM_PARTS; pi++) {
        uint32_t nr = encode_slot_index((stl_part_t)pi, arr, advanced, chord);
        int track_index = slots[nr].track_index;
        const stl_track_t *t;
        uint32_t i;
        if (track_index < 0) continue;
        t = &tracks[track_index];
        for (i = 0; i < t->note_count; i++) {
            uint32_t e = t->notes[i].tick + t->notes[i].gate;
            if (e > end) end = e;
        }
        for (i = 0; i < t->ctrl_count; i++) {
            if (t->ctrl_events[i].tick > end) end = t->ctrl_events[i].tick;
        }
    }
    return end;
}

/* The length a non-Main segment is laid out at, in real bars: the
   LONGEST of the three chords.  stl_sra1_check()'s rule 4 only ever
   compared declared_bars across chords, which stopped guaranteeing
   anything once SRA1_SEGMENT_LENGTH_FROM_REAL_CONTENT started laying
   non-Main segments out at their own real content length instead - two
   chords can declare the same bars and still end at different ticks.
   Taking the max makes the three copies the same size by construction
   and truncates nobody: using Major's own length would cut any chord
   whose content runs longer.
   stl_sra1_slot_bars() reports this same value to the SRA metadata, so
   the two must always be computed by this one function. */
static uint32_t segment_real_bars_max_chord(const stl_slot_t *slots,
                                             const stl_track_t *tracks,
                                             stl_arrangement_t arr, int advanced,
                                             uint32_t real_bar_ticks) {
    uint32_t best = 0;
    int c;
    for (c = 0; c < (int)STL_CHORD_ORDER_COUNT; c++) {
        uint32_t b = real_bars_from_content_end(
                         compute_segment_real_end(slots, tracks, arr, advanced,
                                                   STL_CHORD_ORDER[c]),
                         real_bar_ticks);
        if (b > best) best = b;
    }
    return best;
}


/* Emits exactly one (arrangement, basic/advanced, chord) segment for the
   native/--sra 0 walk (no is_main/target_bars concept here - every
   segment is handled identically), if it has any content: the marker,
   every contributing part's events placed at their own original
   relative tick (no per-bar fill mechanism at all - that's an --sra 1
   only feature), and advances *current_tick by this segment's own
   length (declared_bars-based, or real-content-based under
   SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT - see that macro's own
   comment). part_program[] is this call's own running Program-Change
   dedup state, threaded by the caller across every segment of a single
   emit_container_segments() call, same boundary as before this was
   factored out of that function's own loop body. */
static smf_status_t emit_one_segment(const stl_slot_t *slots, const stl_track_t *tracks,
                                      const char *container_suffix, smf_track_t *meta_track,
                                      part_events_t part_ev[STL_NUM_PARTS],
                                      int part_used[STL_NUM_PARTS], int part_program[STL_NUM_PARTS],
                                      uint32_t *current_tick, uint32_t *last_marker_tick,
                                      stl_arrangement_t arr, uint32_t advi, stl_chord_t chord,
                                      uint32_t real_bar_ticks) {
    int any_content;
    uint32_t segment_bars = compute_segment_bars(slots, tracks, arr, (int)advi, chord, &any_content);
    uint32_t pi;
    uint32_t target_ticks;
    if (!any_content) return SMF_OK;

    /* Computed up front (not after the note-push loop, as it used to be)
       so the note loop below can clip each note's Off to never land past
       this segment's own final length - see that loop's own comment. */
    if (SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT) {
        uint32_t content_end = compute_segment_real_end(slots, tracks, arr, (int)advi, chord);
        uint32_t real_bars = real_bars_from_content_end(content_end, real_bar_ticks);
        target_ticks = real_bars * real_bar_ticks;
    } else {
        target_ticks = segment_bars * STL_BAR_TICKS;
    }

    {
        char label[64];
        uint32_t delta;
        snprintf(label, sizeof(label), "%s%s (%s)%s", stl_arrangement_name(arr),
                 advi ? " Advanced" : "", stl_chord_name(chord), container_suffix);
        delta = *current_tick - *last_marker_tick;
        smf_track_add_meta(meta_track, delta, SMF_META_MARKER,
                            (const uint8_t *)label, (uint32_t)strlen(label));
        *last_marker_tick = *current_tick;
    }

    for (pi = 0; pi < STL_NUM_PARTS; pi++) {
        uint32_t nr = encode_slot_index((stl_part_t)pi, arr, (int)advi, chord);
        int track_index = slots[nr].track_index;
        const stl_track_t *t;
        uint8_t channel;
        uint32_t ci2, ni;

        if (track_index < 0) continue;
        t = &tracks[track_index];
        channel = channel_for_part((stl_part_t)pi);
        part_used[pi] = 1;

        /* Played exactly once, at current_tick, even if this
           part's own declared_bars is shorter than the
           segment's - see stl.h. */
        for (ci2 = 0; ci2 < t->ctrl_count; ci2++) {
            const stl_ctrl_event_t *ev = &t->ctrl_events[ci2];
            uint32_t tick = *current_tick + ev->tick;
            uint8_t status;

            if (ev->kind == STL_CTRL_PROGRAM_CHANGE) {
                if (ev->data1 == (uint8_t)part_program[pi]) continue;
                part_program[pi] = ev->data1;
                status = (uint8_t)(0xC0 | channel);
            } else if (ev->kind == STL_CTRL_CONTROL_CHANGE) {
                status = (uint8_t)(0xB0 | channel);
            } else { /* STL_CTRL_PITCH_BEND */
                status = (uint8_t)(0xE0 | channel);
            }
            if (part_events_push(&part_ev[pi], tick, 0, status, ev->data1, ev->data2)) {
                return SMF_ERR_MEMORY;
            }
        }

        for (ni = 0; ni < t->note_count; ni++) {
            const stl_note_t *n = &t->notes[ni];
            uint32_t onset = *current_tick + n->tick;
            uint32_t seg_end = *current_tick + target_ticks;
            uint32_t off_tick;

            /* A note whose own onset already falls past this segment's
               final length (the below-threshold overrun tail that didn't
               earn an extra bar) is pure rounding noise - drop it
               entirely rather than emit a Note On with no safe place to
               put its Off. A note that starts in time but whose gate
               would carry its Off past the boundary gets its Off clipped
               to the boundary instead, so every segment's notes are
               always fully off before the next segment's own content
               begins. */
            if (onset >= seg_end) continue;
            off_tick = onset + n->gate;
            if (off_tick > seg_end) off_tick = seg_end;

            if (part_events_push(&part_ev[pi], onset, 3,
                                  (uint8_t)(0x90 | channel), n->note, n->velocity)) {
                return SMF_ERR_MEMORY;
            }
            if (part_events_push(&part_ev[pi], off_tick, 2,
                                  (uint8_t)(0x80 | channel), n->note, 64)) {
                return SMF_ERR_MEMORY;
            }
        }
    }

    *current_tick += target_ticks;
    return SMF_OK;
}

/* sra_container2_order selects which of two walk orders container 2
   uses - mirrors emit_container_segments_sra1()'s own container2
   parameter exactly (see its own comment for the full rationale):
   0 (always used for container 1, and for container 2 when this is
   stl_to_smf()'s own plain native call) walks STL_ARRANGEMENT_ORDER
   unchanged; 1 (container 2, --sra 0/stl_to_smf_sra() only - per the
   design that --sra 0 already reflect the 18-slot
   "SRA 節奏格式" skeleton's own IntroC->EndingC->IntroD->EndingD->
   FillInE->Break grouping, not just --sra 1) uses that same grouped
   order instead. stl_to_smf() (no --sra flag) deliberately keeps
   container 2 on the plain order - it never claimed to represent the
   "SRA 節奏格式" skeleton at all, only --sra 0/1/2 do. */
static smf_status_t emit_container_segments(const stl_slot_t *slots, const stl_track_t *tracks,
                                             const char *container_suffix,
                                             int sra_container2_order,
                                             smf_track_t *meta_track,
                                             part_events_t part_ev[STL_NUM_PARTS],
                                             int part_used[STL_NUM_PARTS],
                                             uint32_t *current_tick, uint32_t *last_marker_tick,
                                             const stl_chord_t *chord_order, uint32_t chord_order_count,
                                             uint32_t real_bar_ticks) {
    int part_program[STL_NUM_PARTS];
    uint32_t ai, advi, ci, pi;
    smf_status_t st;

    for (pi = 0; pi < STL_NUM_PARTS; pi++) part_program[pi] = -1;

    if (!sra_container2_order) {
        for (advi = 0; advi < 2; advi++) {
            for (ci = 0; ci < chord_order_count; ci++) {
                stl_chord_t chord = chord_order[ci];
                for (ai = 0; ai < STL_ARRANGEMENT_ORDER_COUNT; ai++) {
                    stl_arrangement_t arr = STL_ARRANGEMENT_ORDER[ai];
                    st = emit_one_segment(slots, tracks, container_suffix, meta_track,
                                           part_ev, part_used, part_program,
                                           current_tick, last_marker_tick, arr, advi, chord,
                                           real_bar_ticks);
                    if (st != SMF_OK) return st;
                }
            }
        }
        return SMF_OK;
    }

    /* The grouped "SRA 節奏格式" order - see this function's own comment. */
    for (advi = 0; advi < 2; advi++) {
        for (ci = 0; ci < chord_order_count; ci++) {
            stl_chord_t chord = chord_order[ci];
            st = emit_one_segment(slots, tracks, container_suffix, meta_track,
                                   part_ev, part_used, part_program,
                                   current_tick, last_marker_tick, STL_ARR_INTRO, advi, chord,
                                   real_bar_ticks);
            if (st != SMF_OK) return st;
            st = emit_one_segment(slots, tracks, container_suffix, meta_track,
                                   part_ev, part_used, part_program,
                                   current_tick, last_marker_tick, STL_ARR_ENDING, advi, chord,
                                   real_bar_ticks);
            if (st != SMF_OK) return st;
        }
    }
    for (ai = 0; ai < 2; ai++) {
        stl_arrangement_t arr = (ai == 0) ? STL_ARR_FILL_TO_VAR : STL_ARR_FILL_TO_ORIG;
        for (advi = 0; advi < 2; advi++) {
            for (ci = 0; ci < chord_order_count; ci++) {
                stl_chord_t chord = chord_order[ci];
                st = emit_one_segment(slots, tracks, container_suffix, meta_track,
                                       part_ev, part_used, part_program,
                                       current_tick, last_marker_tick, arr, advi, chord,
                                       real_bar_ticks);
                if (st != SMF_OK) return st;
            }
        }
    }
    return SMF_OK;
}

/* Common leading meta-track setup (name/tempo/time-signature) shared by
   every stl_to_smf* variant. Returns NULL on allocation failure. */
static smf_track_t *stl_build_header(const stl_file_t *stl, smf_t *smf) {
    smf_track_t *meta_track = smf_add_track(smf);
    if (!meta_track) return NULL;

    if (stl->name[0] != '\0') {
        smf_track_add_meta(meta_track, 0, SMF_META_TRACK_NAME,
                            (const uint8_t *)stl->name, (uint32_t)strlen(stl->name));
    }
    {
        /* See the offset-20..21 file layout comment in stl.h for the
           tempo_divisor -> BPM formula and how it was verified. */
        int bpm = stl_tempo_bpm(stl->tempo_divisor);
        uint32_t usec_per_qn = 60000000u / (uint32_t)bpm;
        uint8_t tempo_bytes[3];
        tempo_bytes[0] = (uint8_t)(usec_per_qn >> 16);
        tempo_bytes[1] = (uint8_t)(usec_per_qn >> 8);
        tempo_bytes[2] = (uint8_t)(usec_per_qn);
        smf_track_add_meta(meta_track, 0, SMF_META_SET_TEMPO, tempo_bytes, 3);
    }
    {
        uint8_t ts_bytes[4];
        ts_bytes[0] = stl->time_sig_num[0];
        ts_bytes[1] = stl->time_sig_den_pow2[0];
        ts_bytes[2] = 24; /* MIDI clocks per click - not stored in .STL, using the SMF-recommended default */
        ts_bytes[3] = 8;  /* 32nd-notes per quarter - ditto */
        smf_track_add_meta(meta_track, 0, SMF_META_TIME_SIGNATURE, ts_bytes, 4);
    }
    return meta_track;
}

/* Common trailing per-part track emission (sort, write, name, EOT) shared
   by every stl_to_smf* variant. */
static smf_status_t stl_finish_tracks(smf_t *smf, part_events_t part_ev[STL_NUM_PARTS],
                                       const int part_used[STL_NUM_PARTS]) {
    uint32_t pi;
    for (pi = 0; pi < STL_NUM_PARTS; pi++) {
        smf_track_t *mtrk;
        uint32_t last_tick, ei;

        if (!part_used[pi]) continue;

        mtrk = smf_add_track(smf);
        if (!mtrk) return SMF_ERR_MEMORY;

        smf_track_add_meta(mtrk, 0, SMF_META_TRACK_NAME,
                            (const uint8_t *)stl_part_name((stl_part_t)pi),
                            (uint32_t)strlen(stl_part_name((stl_part_t)pi)));

        qsort(part_ev[pi].events, part_ev[pi].count, sizeof(raw_event_t), raw_event_cmp);

        last_tick = 0;
        for (ei = 0; ei < part_ev[pi].count; ei++) {
            const raw_event_t *e = &part_ev[pi].events[ei];
            uint32_t delta = e->tick - last_tick;

            /* last_tick advances ONLY when the event was actually
               written.  smf_track_add_midi() rejects anything it cannot
               encode (status outside 80-EF, or a data byte with bit 7
               set), and this loop used to ignore that status: the event
               vanished AND its delta vanished with it, because
               last_tick was advanced to the dropped event's own tick
               regardless.  Every later event in that one track then
               landed `delta` ticks EARLY, permanently - a silent,
               cumulative timing corruption affecting just the one part:
               that one channel's per-bar fills end up off the bar grid
               while every other channel stays aligned.  Skipping the
               advance keeps the next
               event's delta measured from the last byte actually in the
               stream, so a dropped event costs its own content and
               nothing else. */
            if (smf_track_add_midi(mtrk, delta, e->status,
                                    e->data1, e->data2) != SMF_OK) continue;
            last_tick = e->tick;
        }

        smf_track_add_end_of_track(mtrk, 0);
    }
    return SMF_OK;
}

static uint32_t stl_gcd_u32(uint32_t a, uint32_t b) {
    while (b != 0) { uint32_t t = b; b = a % b; a = t; }
    return a;
}

static uint32_t stl_lcm_u32(uint32_t a, uint32_t b) {
    if (a == 0) return b;
    if (b == 0) return a;
    return a / stl_gcd_u32(a, b) * b;
}

/* The four "Main" slots in SRA letter terms: MainA/B (container one,
   Basic, Original/Variation), MainC/D (container one, Advanced,
   Original/Variation) - Main-type content never appears in container two, so this table only ever looks at the primary
   container. */
static const struct { stl_arrangement_t arr; int advanced; } STL_SRA_MAIN_SLOTS[4] = {
    { STL_ARR_ORIGINAL,  0 }, /* MainA */
    { STL_ARR_VARIATION, 0 }, /* MainB */
    { STL_ARR_ORIGINAL,  1 }, /* MainC */
    { STL_ARR_VARIATION, 1 }  /* MainD */
};

/* SRA stage 1's preconditions and
   the one extra number its emitter needs: main_lcm, the GLOBAL LCM of
   every MainA/B/C/D value actually present across ALL THREE chords (12
   values, not 4) - so every Main segment in the output ends up the same
   length regardless of which chord it belongs to, by design
   explicit choice. Returns 0 (and leaves *out_main_lcm unspecified) if any
   precondition fails, checked across all three chords - the caller must
   reject the whole file rather than guess at a fill. */
static int stl_main_slot_index(stl_arrangement_t arr, int adv) {
    if (arr == STL_ARR_ORIGINAL)  return adv ? 2 : 0;
    if (arr == STL_ARR_VARIATION) return adv ? 3 : 1;
    return -1;
}

static int stl_sra1_check(const stl_file_t *stl, uint32_t out_main_bars[4]) {
    int advi, fi, any, i, ci;
    uint32_t slot_lcm[4] = { 0, 0, 0, 0 };
    uint32_t main_lcm = 0;
    uint32_t real_bar_ticks = stl_real_bar_ticks(stl);
    static const stl_arrangement_t FILLS[2] = { STL_ARR_FILL_TO_VAR, STL_ARR_FILL_TO_ORIG };

    /* 1. Every Fill-type segment, in both containers, must be <= 1 real bar. */
    for (ci = 0; ci < (int)STL_CHORD_ORDER_COUNT; ci++) {
        stl_chord_t chord = STL_CHORD_ORDER[ci];
        for (advi = 0; advi < 2; advi++) {
            for (fi = 0; fi < 2; fi++) {
                compute_segment_bars(stl->slots, stl->tracks, FILLS[fi], advi,
                                     chord, &any);
                if (any) {
                    uint32_t content_end = compute_segment_real_end(stl->slots, stl->tracks,
                                                                     FILLS[fi], advi, chord);
                    if (real_bars_from_content_end(content_end, real_bar_ticks) > 1) return 0;
                }
                if (stl->has_variation2) {
                    compute_segment_bars(stl->slots2, stl->tracks2, FILLS[fi], advi,
                                         chord, &any);
                    if (any) {
                        uint32_t content_end = compute_segment_real_end(stl->slots2, stl->tracks2,
                                                                         FILLS[fi], advi, chord);
                        if (real_bars_from_content_end(content_end, real_bar_ticks) > 1) return 0;
                    }
                }
            }
        }
    }

        /* 2. MainA/B/C/D for this chord: fold into the global LCM. For a
           genuinely non-4/4 file, this slot's own bars is a REAL bar
           count (real_bars_from_content_end() of its own real note/ctrl
           content) - by design that Main's
           repeat grid itself step in real bars, so every repetition
           boundary lands on a real downbeat instead of drifting through
           STL_BAR_TICKS's fixed-480 grid - in a 3/4 file, a per-bar CC
           refresh meant for beat 1 otherwise lands on beat 2 or 3. For a
           4/4-equivalent file (real_bar_ticks == STL_BAR_TICKS, the
           common case), this instead stays the ORIGINAL
           declared-bars-based `bars` value - see track_real_bars()'s own
           comment for why unconditionally switching to real content is
           wrong there.

           This no longer rejects a file whose contributing parts' own
           bar counts don't evenly divide this slot's own bars (an
           earlier version of this check did) - by design
           request: emit_part_bars_sra1() now floor-divides instead
           (reps = target_bars/part_bars, rounded down) and pads
           whatever's left with per-bar CC/PC fills only (no note
           repeat), the same "play once, then go quiet for the rest"
           philosophy this project's native/--sra 0 output already uses
           for a part whose declared_bars is shorter than its segment.
           A part whose real content lands exactly on a bar boundary
           while the others taper into their last bar measures one bar
           short of the slot; that is now a 1-rep playthrough plus a bar
           of padding rather than an outright rejection. */
    /* 2. Per-Main 3-chord LCM: align Major/minor/7th within each Main A/B/C/D. */
    for (i = 0; i < 4; i++) {
        for (ci = 0; ci < (int)STL_CHORD_ORDER_COUNT; ci++) {
            stl_chord_t chord = STL_CHORD_ORDER[ci];
            uint32_t bars, real_bars;
            bars = compute_segment_bars(stl->slots, stl->tracks, STL_SRA_MAIN_SLOTS[i].arr,
                                         STL_SRA_MAIN_SLOTS[i].advanced, chord, &any);
            if (!any) continue;
            if (real_bar_ticks == STL_BAR_TICKS) {
                real_bars = bars;
            } else {
                uint32_t content_end = compute_segment_real_end(stl->slots, stl->tracks,
                                                                  STL_SRA_MAIN_SLOTS[i].arr,
                                                                  STL_SRA_MAIN_SLOTS[i].advanced, chord);
                real_bars = real_bars_from_content_end(content_end, real_bar_ticks);
            }
            slot_lcm[i] = stl_lcm_u32(slot_lcm[i], real_bars);
        }
    }

    /* 3. Cross-Main LCM: when SRA1_MAIN_LCM is enabled, fold Main A/B/C/D
          into a single global LCM; otherwise each Main keeps its own slot_lcm[i]. */
#if SRA1_MAIN_LCM
    for (i = 0; i < 4; i++) {
        if (slot_lcm[i] > 0) main_lcm = stl_lcm_u32(main_lcm, slot_lcm[i]);
    }
    if (main_lcm > (uint32_t)SRA1_MAIN_MAX_BARS) return 0;
    for (i = 0; i < 4; i++) {
        out_main_bars[i] = (slot_lcm[i] > 0) ? main_lcm : 0;
    }
#else
    (void)main_lcm;
    for (i = 0; i < 4; i++) {
        if (slot_lcm[i] > (uint32_t)SRA1_MAIN_MAX_BARS) return 0;
        out_main_bars[i] = slot_lcm[i];
    }
#endif

    /* 4. IntroA/B/C/D and EndingA/B/C/D (Intro/Ending, Basic and
       Advanced, both containers) must have the SAME bar count - and the
       same presence/absence - across all three chords. Every other
       segment type either tolerates a chord-to-chord difference (Main,
       folded into the global LCM above) or is constrained to <=1 bar
       regardless (Fill), but Intro/Ending just play once at their own
       segment_bars with no such accommodation, so a chord-to-chord
       mismatch here would leave no single consistent length to use.
       Not expected to occur in practice, but checked rather than
       assumed. */
    {
        static const stl_arrangement_t INTRO_ENDING[2] = { STL_ARR_INTRO, STL_ARR_ENDING };
        int ie, container;
        for (container = 0; container < 2; container++) {
            const stl_slot_t *cslots = container ? stl->slots2 : stl->slots;
            const stl_track_t *ctracks = container ? stl->tracks2 : stl->tracks;
            if (container && !stl->has_variation2) continue;
            for (ie = 0; ie < 2; ie++) {
                for (advi = 0; advi < 2; advi++) {
                    uint32_t bars0 = 0, real0 = 0;
                    int any0 = 0, c;
                    for (c = 0; c < (int)STL_CHORD_ORDER_COUNT; c++) {
                        uint32_t b = compute_segment_bars(cslots, ctracks, INTRO_ENDING[ie], advi,
                                                           STL_CHORD_ORDER[c], &any);
                        /* Intro is emitted at each chord's OWN real
                           content length (see emit_one_segment_sra1()),
                           so its declared length agreeing across chords
                           is not enough - the real length has to agree
                           too, or the three copies come out different
                           sizes.  Ending needs no such check: it is
                           emitted at segment_real_bars_max_chord(), so
                           its three copies are equal by construction.
                           The declared-bars comparison below still runs
                           for Ending, unchanged - it is now redundant
                           rather than load-bearing. */
                        uint32_t r = 0;
                        if (INTRO_ENDING[ie] == STL_ARR_INTRO &&
                            SRA1_SEGMENT_LENGTH_FROM_REAL_CONTENT) {
                            r = real_bars_from_content_end(
                                    compute_segment_real_end(cslots, ctracks,
                                                             INTRO_ENDING[ie], advi,
                                                             STL_CHORD_ORDER[c]),
                                    real_bar_ticks);
                        }
                        if (c == 0) { bars0 = b; any0 = any; real0 = r; }
                        else if (any != any0 || (any && b != bars0)) return 0;
                        else if (any && r != real0) return 0;
                    }
                }
            }
        }
    }

    return 1;
}

/* One part's running Bank Select/Program Change state, threaded through
   every segment of a single emit_container_segments_sra1() call (reset
   to "unknown" - all -1 - at the start of that call, same boundary as
   the old part_program[] dedup array this replaces) - see
   emit_part_bars_sra1()'s SRA1_REFRESH_PATCH_PER_BAR fill logic below.
   -1 in program/bank_msb/bank_lsb means "never set yet", so there is
   nothing to refresh with. volume/pan are different: they are
   initialized to the GM-standard defaults (100/64, never -1) by
   emit_container_segments_sra1(), per SRA1_REFRESH_VOLUME_PER_BAR/
   SRA1_REFRESH_PAN_PER_BAR's own comment - "never set yet" still means
   something concrete (the GM default) for these two. */
typedef struct {
    int program;
    int bank_msb;
    int bank_lsb;
    int volume;
    int pan;
    int expression;
} sra1_patch_t;

/* Pushes a SRA1_REFRESH_PATCH_PER_BAR fill at `tick`: Bank Select
   (CC#0/CC#32, only the components actually known) followed by Program
   Change, reflecting *st as-is - never mutates it. No-op if st->program
   is still -1 (nothing has ever set this part's program, so there is
   nothing meaningful to refresh). Tiebreak 0, same group as a real
   Program Change/Control Change - see raw_event_cmp()'s comment for why
   that tiebreak is the one that must always precede same-tick Note On. */
static int sra1_push_patch_fill(part_events_t *pe, uint32_t tick, uint8_t channel,
                                 const sra1_patch_t *st) {
    if (st->program < 0) return 0;
    if (st->bank_msb >= 0 &&
        part_events_push(pe, tick, 0, (uint8_t)(0xB0 | channel),
                          (uint8_t)MIDI_CC_BANK_SELECT_MSB, (uint8_t)st->bank_msb)) return -1;
    if (st->bank_lsb >= 0 &&
        part_events_push(pe, tick, 0, (uint8_t)(0xB0 | channel),
                          (uint8_t)MIDI_CC_BANK_SELECT_LSB, (uint8_t)st->bank_lsb)) return -1;
    return part_events_push(pe, tick, 0, (uint8_t)(0xC0 | channel), (uint8_t)st->program, 0);
}

/* Pushes a SRA1_RESET_PITCH_BEND_PER_BAR fill at `tick`: Pitch Bend back
   to its 14-bit CENTER value (8192 = LSB 0x00/MSB 0x40) - NOT 0, which
   would be the maximum downward bend instead of "no bend". Unconditional:
   doesn't depend on any tracked state, always the same fixed value. */
static int sra1_push_pb_reset(part_events_t *pe, uint32_t tick, uint8_t channel) {
    return part_events_push(pe, tick, 0, (uint8_t)(0xE0 | channel), 0x00, 0x40);
}

/* Pushes a SRA1_RESET_MODULATION_PER_BAR fill at `tick`: Modulation
   (CC#1) back to 0. Unconditional, same reasoning as the Pitch Bend
   reset above. */
static int sra1_push_mod_reset(part_events_t *pe, uint32_t tick, uint8_t channel) {
    return part_events_push(pe, tick, 0, (uint8_t)(0xB0 | channel),
                             (uint8_t)MIDI_CC_MODULATION, 0);
}

/* Pushes a SRA1_REFRESH_VOLUME_PER_BAR fill at `tick`: Control Change #7
   (Volume) reflecting st->volume as-is. Unlike sra1_push_patch_fill(),
   never a no-op - st->volume is never -1 (see sra1_patch_t's comment). */
static int sra1_push_volume_fill(part_events_t *pe, uint32_t tick, uint8_t channel,
                                  const sra1_patch_t *st) {
    return part_events_push(pe, tick, 0, (uint8_t)(0xB0 | channel),
                             (uint8_t)MIDI_CC_VOLUME, (uint8_t)st->volume);
}

/* Pushes a SRA1_REFRESH_PAN_PER_BAR fill at `tick`: Control Change #10
   (Pan) reflecting st->pan as-is - same "never a no-op" reasoning as
   sra1_push_volume_fill() above. */
static int sra1_push_pan_fill(part_events_t *pe, uint32_t tick, uint8_t channel,
                               const sra1_patch_t *st) {
    return part_events_push(pe, tick, 0, (uint8_t)(0xB0 | channel),
                             (uint8_t)MIDI_CC_PAN, (uint8_t)st->pan);
}

/* Pushes a SRA1_REFRESH_EXPRESSION_PER_BAR fill at `tick`: Control Change
   #11 (Expression) reflecting st->expression as-is - same "never a
   no-op" reasoning as sra1_push_volume_fill()/sra1_push_pan_fill()
   above (st->expression is never -1). */
static int sra1_push_expression_fill(part_events_t *pe, uint32_t tick, uint8_t channel,
                                      const sra1_patch_t *st) {
    return part_events_push(pe, tick, 0, (uint8_t)(0xB0 | channel),
                             (uint8_t)MIDI_CC_EXPRESSION, (uint8_t)st->expression);
}

/* Pushes a SRA1_INCLUDE_GCV_PER_BAR marker at `tick`: a Control Change
   on this part's own output channel, MIDI_CC_SRA_GCV, value
   OFF/ON - see that macro's own comment. Tiebreak 0, same group as the
   other bar-head fills above, though - unlike those - there is no real
   event this could ever collide with (GCV has no native on-disk
   counterpart), so it is always pushed, never skipped.

   It used to be a Sequencer-Specific (FF 7F) meta event with payload
   ASCII "GCV" + a state byte. A meta event carries no channel of its
   own, so stage 2's merge into SMF format 0 (smf_to_format0(), one
   track for every channel) left the per-bar GCV markers of all the
   channels interleaved and indistinguishable - a .STY can genuinely
   have on and off at the same tick on different channels, so that was
   real data loss, not just redundancy. A Control Change carries its
   channel in the status byte, so the format 0 merge is lossless and the
   SRA engine - which parses channel messages but discards meta events -
   can see it at all. */
static int sra1_push_gcv(part_events_t *pe, uint32_t tick, uint8_t channel, int on) {
    return part_events_push(pe, tick, 0, (uint8_t)(0xB0 | channel),
                            (uint8_t)MIDI_CC_SRA_GCV,
                            (uint8_t)(on ? STL_SUSTAIN_TRANSITION_MODE
                                         : MIDI_CC_SRA_GCV_OFF));
}

/* Emits one part's worth of events (Program Change/Control Change/Pitch
   Bend, then notes) for one segment, bar by bar, folding in the
   SRA1_REFRESH_PATCH_PER_BAR/SRA1_RESET_PITCH_BEND_PER_BAR/
   SRA1_RESET_MODULATION_PER_BAR/SRA1_REFRESH_VOLUME_PER_BAR/
   SRA1_REFRESH_PAN_PER_BAR "每小節開頭補值" fills (see their own macro
   comments - CC7/CC10 follow exactly the has_patch/has_pb/has_mod shape
   below, just with carry->volume/carry->pan never starting at -1)
   alongside the pre-existing Main-segment note-repeat fill (see
   emit_container_segments_sra1()'s own header comment).

   t/channel/seg_tick are this part's track, output channel, and this
   segment's absolute start tick; part_bars is this part's own bar count
   (track_bars(t)); target_bars is how many bars this segment's OUTPUT
   actually spans - equal to part_bars unless this is a Main segment
   being looped to main_lcm (is_main, target_bars a confirmed multiple of
   part_bars - see stl_sra1_check()) or a non-Main segment where another
   part's own content is longer (part_bars < target_bars, reps forced to
   1 - see below); carry is this part's running patch state, shared
   across every segment of the whole container (the caller owns it and
   passes the same sra1_patch_t through every call).

   The per-bar fill rule, walked bar by bar over this part's own
   part_bars (rep 0 - the one pass with real ctrl_events):
   - first, any of this part's OWN ctrl_events landing exactly at this
     bar's first tick are applied (updating carry and setting
     has_patch/has_pb/has_mod), so a bar whose head already changes
     something doesn't ALSO get a redundant fill of the same kind.
   - carry is then snapshotted into bar_state[j] - the value effective
     for (the bulk of) this bar - for later repeats of this same bar to
     mirror (see below).
   - a fill of each kind is pushed at the bar's own tick UNLESS that same
     bar's head already supplied one (has_patch/has_pb/has_mod) -
     reflecting carry exactly as it stood after the head-tick events
     above (which, whenever a fill is actually needed, is unchanged
     from before this bar - nothing at this bar's head changed it).
   - this part's remaining (non-head-tick) ctrl_events within the bar are
     then applied, further updating carry for the NEXT bar's snapshot.

   A Main segment's LCM repeat (reps>1) has NO real ctrl_events beyond
   the first part_bars - the loop above only ever runs once - so every
   later repeat's bar j is filled unconditionally from bar_state[j], the
   value that was effective during the ORIGINAL bar j. This is what
   makes a later repeat's bar 0 reuse the ORIGINAL bar 0's value rather
   than whatever the previous repeat's last bar changed carry to - per
   the rule.

   A non-Main segment where this part's own part_bars is shorter than
   target_bars (reps forced to 1, see emit_container_segments_sra1())
   gets no note repeat (unchanged from before this feature), but its
   trailing silent bars still get the fill, holding carry as it stood
   once this part's own real content ran out.

   A Main segment where part_bars does NOT evenly divide target_bars
   (stl_sra1_check() no longer rejects this - see that function's own
   comment) gets reps = floor(target_bars/part_bars) full playthroughs,
   then the SAME trailing-silent-bars fill below covers whatever's left
   (target_bars - reps*part_bars bars) - the identical "play through
   once, then go quiet for the rest" philosophy this project's native/
   --sra 0 output already uses for a part whose declared_bars is shorter
   than its segment, just with a floor-divided whole number of
   playthroughs first instead of exactly one. */
static smf_status_t emit_part_bars_sra1(const stl_track_t *t, uint8_t channel,
                                         uint32_t seg_tick, uint32_t part_bars,
                                         uint32_t target_bars, int is_main,
                                         uint32_t bar_ticks,
                                         part_events_t *pe, sra1_patch_t *carry) {
    uint32_t reps = (is_main && part_bars > 0) ? target_bars / part_bars : 1;
    /* bar_ticks is the unit part_bars/target_bars themselves are counted
       in - real_bar_ticks for Main (is_main, the only live caller under
       current defines: see this function's own call site), STL_BAR_TICKS
       otherwise (the dead-under-current-defines non-Main path, kept
       correct rather than deleted). By design, Main's repeat grid steps
       in real bars, not a fixed 480-tick unit, so every repetition
       boundary lands on a real downbeat: in a 3/4 file a per-bar CC
       refresh meant for beat 1 would otherwise land on beat 2 or 3.
       cycle_ticks is only used
       below to keep every note's Off inside its own cycle BEFORE that
       cycle gets replayed `reps` times - fixing it once here, ahead of
       the reps loop, means every repeat (and the boundary into the next
       segment after the last repeat) automatically inherits the same
       guarantee, with no separate per-repeat check and no threshold
       needed (we're never deciding whether to add a bar, just keeping
       content inside the bar count that was already decided). */
    uint32_t cycle_ticks = part_bars * bar_ticks;
    int need_snapshot = (reps > 1) || (target_bars > part_bars);
    int gcv_on = t->acv_count > 0; /* constant for this whole track - see
                                       SRA1_INCLUDE_GCV_PER_BAR's comment */
    sra1_patch_t *bar_state = NULL;
    uint32_t ctrl_idx = 0, j, rep, ni;
    smf_status_t result = SMF_OK;

    if (need_snapshot) {
        bar_state = malloc((size_t)part_bars * sizeof(sra1_patch_t));
        if (!bar_state) return SMF_ERR_MEMORY;
    }

    for (j = 0; j < part_bars; j++) {
        uint32_t bar_local = j * bar_ticks;
        uint32_t bar_tick = seg_tick + bar_local;
        int has_patch = 0, has_pb = 0, has_mod = 0, has_volume = 0, has_pan = 0, has_expression = 0;

        while (ctrl_idx < t->ctrl_count && t->ctrl_events[ctrl_idx].tick == bar_local) {
            const stl_ctrl_event_t *ev = &t->ctrl_events[ctrl_idx];
            uint32_t tick = seg_tick + ev->tick;
            uint8_t status;

            if (ev->kind == STL_CTRL_PROGRAM_CHANGE) {
                carry->program = ev->data1;
                has_patch = 1;
                status = (uint8_t)(0xC0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, 0)) { result = SMF_ERR_MEMORY; goto done; }
            } else if (ev->kind == STL_CTRL_CONTROL_CHANGE) {
                if (ev->data1 == MIDI_CC_BANK_SELECT_MSB) { carry->bank_msb = ev->data2; has_patch = 1; }
                else if (ev->data1 == MIDI_CC_BANK_SELECT_LSB) { carry->bank_lsb = ev->data2; has_patch = 1; }
                else if (ev->data1 == MIDI_CC_MODULATION) has_mod = 1;
                else if (ev->data1 == MIDI_CC_VOLUME) { carry->volume = ev->data2; has_volume = 1; }
                else if (ev->data1 == MIDI_CC_PAN) { carry->pan = ev->data2; has_pan = 1; }
                else if (ev->data1 == MIDI_CC_EXPRESSION) { carry->expression = ev->data2; has_expression = 1; }
                status = (uint8_t)(0xB0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            } else { /* STL_CTRL_PITCH_BEND */
                has_pb = 1;
                status = (uint8_t)(0xE0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            }
            ctrl_idx++;
        }

        if (bar_state) bar_state[j] = *carry;

        if (SRA1_REFRESH_PATCH_PER_BAR && !has_patch &&
            sra1_push_patch_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_RESET_PITCH_BEND_PER_BAR && !has_pb &&
            sra1_push_pb_reset(pe, bar_tick, channel)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_RESET_MODULATION_PER_BAR && !has_mod &&
            sra1_push_mod_reset(pe, bar_tick, channel)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_REFRESH_VOLUME_PER_BAR && !has_volume &&
            sra1_push_volume_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_REFRESH_PAN_PER_BAR && !has_pan &&
            sra1_push_pan_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_REFRESH_EXPRESSION_PER_BAR && !has_expression &&
            sra1_push_expression_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_INCLUDE_GCV_PER_BAR && sra1_push_gcv(pe, bar_tick, channel, gcv_on)) {
            result = SMF_ERR_MEMORY; goto done;
        }

        while (ctrl_idx < t->ctrl_count && t->ctrl_events[ctrl_idx].tick < bar_local + bar_ticks) {
            const stl_ctrl_event_t *ev = &t->ctrl_events[ctrl_idx];
            uint32_t tick = seg_tick + ev->tick;
            uint8_t status;

            if (ev->kind == STL_CTRL_PROGRAM_CHANGE) {
                carry->program = ev->data1;
                status = (uint8_t)(0xC0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, 0)) { result = SMF_ERR_MEMORY; goto done; }
            } else if (ev->kind == STL_CTRL_CONTROL_CHANGE) {
                if (ev->data1 == MIDI_CC_BANK_SELECT_MSB) carry->bank_msb = ev->data2;
                else if (ev->data1 == MIDI_CC_BANK_SELECT_LSB) carry->bank_lsb = ev->data2;
                else if (ev->data1 == MIDI_CC_VOLUME) carry->volume = ev->data2;
                else if (ev->data1 == MIDI_CC_PAN) carry->pan = ev->data2;
                else if (ev->data1 == MIDI_CC_EXPRESSION) carry->expression = ev->data2;
                status = (uint8_t)(0xB0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            } else {
                status = (uint8_t)(0xE0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            }
            ctrl_idx++;
        }
    }
    /* Any leftover ctrl_events beyond part_bars*bar_ticks shouldn't
       normally occur - track_real_bars()/track_bars() round up to cover
       every event - but emitted defensively rather than silently
       dropped. */
    for (; ctrl_idx < t->ctrl_count; ctrl_idx++) {
        const stl_ctrl_event_t *ev = &t->ctrl_events[ctrl_idx];
        uint32_t tick = seg_tick + ev->tick;
        uint8_t status;
        if (ev->kind == STL_CTRL_PROGRAM_CHANGE) {
            carry->program = ev->data1;
            status = (uint8_t)(0xC0 | channel);
            if (part_events_push(pe, tick, 0, status, ev->data1, 0)) { result = SMF_ERR_MEMORY; goto done; }
        } else if (ev->kind == STL_CTRL_CONTROL_CHANGE) {
            if (ev->data1 == MIDI_CC_BANK_SELECT_MSB) carry->bank_msb = ev->data2;
            else if (ev->data1 == MIDI_CC_BANK_SELECT_LSB) carry->bank_lsb = ev->data2;
            else if (ev->data1 == MIDI_CC_VOLUME) carry->volume = ev->data2;
            else if (ev->data1 == MIDI_CC_PAN) carry->pan = ev->data2;
            else if (ev->data1 == MIDI_CC_EXPRESSION) carry->expression = ev->data2;
            status = (uint8_t)(0xB0 | channel);
            if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
        } else {
            status = (uint8_t)(0xE0 | channel);
            if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
        }
    }

    for (rep = 0; rep < reps; rep++) {
        uint32_t rep_offset = rep * part_bars * bar_ticks;

        if (rep > 0) {
            for (j = 0; j < part_bars; j++) {
                uint32_t bar_tick = seg_tick + rep_offset + j * bar_ticks;
                if (SRA1_REFRESH_PATCH_PER_BAR &&
                    sra1_push_patch_fill(pe, bar_tick, channel, &bar_state[j])) {
                    result = SMF_ERR_MEMORY; goto done;
                }
                if (SRA1_RESET_PITCH_BEND_PER_BAR && sra1_push_pb_reset(pe, bar_tick, channel)) {
                    result = SMF_ERR_MEMORY; goto done;
                }
                if (SRA1_RESET_MODULATION_PER_BAR && sra1_push_mod_reset(pe, bar_tick, channel)) {
                    result = SMF_ERR_MEMORY; goto done;
                }
                if (SRA1_REFRESH_VOLUME_PER_BAR &&
                    sra1_push_volume_fill(pe, bar_tick, channel, &bar_state[j])) {
                    result = SMF_ERR_MEMORY; goto done;
                }
                if (SRA1_REFRESH_PAN_PER_BAR &&
                    sra1_push_pan_fill(pe, bar_tick, channel, &bar_state[j])) {
                    result = SMF_ERR_MEMORY; goto done;
                }
                if (SRA1_REFRESH_EXPRESSION_PER_BAR &&
                    sra1_push_expression_fill(pe, bar_tick, channel, &bar_state[j])) {
                    result = SMF_ERR_MEMORY; goto done;
                }
                if (SRA1_INCLUDE_GCV_PER_BAR && sra1_push_gcv(pe, bar_tick, channel, gcv_on)) {
                    result = SMF_ERR_MEMORY; goto done;
                }
            }
        }

        for (ni = 0; ni < t->note_count; ni++) {
            const stl_note_t *n = &t->notes[ni];
            uint32_t onset = seg_tick + rep_offset + n->tick;
            uint32_t off_tick;

            /* Same rule as emit_one_segment()'s/emit_part_bars_sra1_realbar()'s
               own note loops: a note whose own onset is already past this
               part's own cycle length is dropped entirely; a note that
               starts in time but whose gate would carry its Off past the
               cycle boundary gets its Off clipped to that boundary
               instead - applied here, before rep_offset repeats this same
               content, so it holds for every repeat automatically. */
            if (n->tick >= cycle_ticks) continue;
            off_tick = onset + n->gate;
            if (n->tick + n->gate > cycle_ticks) {
                off_tick = seg_tick + rep_offset + cycle_ticks;
            }

            if (part_events_push(pe, onset, 3, (uint8_t)(0x90 | channel), n->note, n->velocity)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (part_events_push(pe, off_tick, 2, (uint8_t)(0x80 | channel), n->note, 64)) {
                result = SMF_ERR_MEMORY; goto done;
            }
        }
    }

    /* Trailing silent bars beyond this part's own content, up to
       target_bars - covers two distinct cases that both reduce to "some
       bars at the end aren't covered by the reps loop above": a non-Main
       segment where another part's content is longer (reps forced to 1,
       see emit_container_segments_sra1()/stl_sra1_check() gating), and
       (since stl_sra1_check() no longer requires part_bars to evenly
       divide target_bars - see that function's own comment) a Main
       segment whose floor-divided reps*part_bars still falls short of
       target_bars. Either way the condition is the same: only run when
       the reps loop hasn't already covered every bar (when it has,
       reps*part_bars == target_bars exactly and this must NOT also run -
       it would duplicate the fill that loop already pushed at the very
       same ticks). */
    if (reps * part_bars < target_bars) {
        for (j = reps * part_bars; j < target_bars; j++) {
            uint32_t bar_tick = seg_tick + j * bar_ticks;
            if (SRA1_REFRESH_PATCH_PER_BAR && sra1_push_patch_fill(pe, bar_tick, channel, carry)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (SRA1_RESET_PITCH_BEND_PER_BAR && sra1_push_pb_reset(pe, bar_tick, channel)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (SRA1_RESET_MODULATION_PER_BAR && sra1_push_mod_reset(pe, bar_tick, channel)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (SRA1_REFRESH_VOLUME_PER_BAR && sra1_push_volume_fill(pe, bar_tick, channel, carry)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (SRA1_REFRESH_PAN_PER_BAR && sra1_push_pan_fill(pe, bar_tick, channel, carry)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (SRA1_REFRESH_EXPRESSION_PER_BAR && sra1_push_expression_fill(pe, bar_tick, channel, carry)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (SRA1_INCLUDE_GCV_PER_BAR && sra1_push_gcv(pe, bar_tick, channel, gcv_on)) {
                result = SMF_ERR_MEMORY; goto done;
            }
        }
    }

done:
    free(bar_state);
    return result;
}

/* SRA1_SEGMENT_LENGTH_FROM_REAL_CONTENT's own version of the function
   above, for NON-MAIN segments only (is_main is always false for every
   caller of this function - Main segments keep using
   emit_part_bars_sra1() above, completely unchanged). There is no
   "repeat note content to fill an LCM gap" concept for non-Main
   segments (that's Main-only, never applies here), so this is always a
   single bar-by-bar pass over [0, target_ticks) - no reps loop, no
   bar_state snapshot/mirror, no separate "this part's own bars" vs
   "trailing bars up to the segment's longer length" split: target_ticks
   already reflects the segment's own real content end (the max across
   every contributing part - see compute_segment_real_end()), rounded up
   to a whole real bar, so one pass to target_ticks inherently covers
   both this part's own content AND any trailing bars needed because
   another part's content ran longer. The only other difference from
   emit_part_bars_sra1(): the per-bar fill grid itself is real_bar_ticks
   (this file's own real bar length), not STL_BAR_TICKS - by design
   explicit requirement that fills land on real downbeats, not just the
   segment-to-segment gap. target_ticks is always an exact multiple of
   real_bar_ticks (the caller's own ceiling computation guarantees this),
   so the loop below never needs a "leftover partial bar" case. */
static smf_status_t emit_part_bars_sra1_realbar(const stl_track_t *t, uint8_t channel,
                                                  uint32_t seg_tick, uint32_t target_ticks,
                                                  uint32_t real_bar_ticks,
                                                  part_events_t *pe, sra1_patch_t *carry) {
    int gcv_on = t->acv_count > 0;
    uint32_t ctrl_idx = 0, bar_local, ni;
    smf_status_t result = SMF_OK;

    for (bar_local = 0; bar_local < target_ticks; bar_local += real_bar_ticks) {
        uint32_t bar_tick = seg_tick + bar_local;
        int has_patch = 0, has_pb = 0, has_mod = 0, has_volume = 0, has_pan = 0, has_expression = 0;

        while (ctrl_idx < t->ctrl_count && t->ctrl_events[ctrl_idx].tick == bar_local) {
            const stl_ctrl_event_t *ev = &t->ctrl_events[ctrl_idx];
            uint32_t tick = seg_tick + ev->tick;
            uint8_t status;

            if (ev->kind == STL_CTRL_PROGRAM_CHANGE) {
                carry->program = ev->data1;
                has_patch = 1;
                status = (uint8_t)(0xC0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, 0)) { result = SMF_ERR_MEMORY; goto done; }
            } else if (ev->kind == STL_CTRL_CONTROL_CHANGE) {
                if (ev->data1 == MIDI_CC_BANK_SELECT_MSB) { carry->bank_msb = ev->data2; has_patch = 1; }
                else if (ev->data1 == MIDI_CC_BANK_SELECT_LSB) { carry->bank_lsb = ev->data2; has_patch = 1; }
                else if (ev->data1 == MIDI_CC_MODULATION) has_mod = 1;
                else if (ev->data1 == MIDI_CC_VOLUME) { carry->volume = ev->data2; has_volume = 1; }
                else if (ev->data1 == MIDI_CC_PAN) { carry->pan = ev->data2; has_pan = 1; }
                else if (ev->data1 == MIDI_CC_EXPRESSION) { carry->expression = ev->data2; has_expression = 1; }
                status = (uint8_t)(0xB0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            } else { /* STL_CTRL_PITCH_BEND */
                has_pb = 1;
                status = (uint8_t)(0xE0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            }
            ctrl_idx++;
        }

        if (SRA1_REFRESH_PATCH_PER_BAR && !has_patch &&
            sra1_push_patch_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_RESET_PITCH_BEND_PER_BAR && !has_pb &&
            sra1_push_pb_reset(pe, bar_tick, channel)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_RESET_MODULATION_PER_BAR && !has_mod &&
            sra1_push_mod_reset(pe, bar_tick, channel)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_REFRESH_VOLUME_PER_BAR && !has_volume &&
            sra1_push_volume_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_REFRESH_PAN_PER_BAR && !has_pan &&
            sra1_push_pan_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_REFRESH_EXPRESSION_PER_BAR && !has_expression &&
            sra1_push_expression_fill(pe, bar_tick, channel, carry)) { result = SMF_ERR_MEMORY; goto done; }
        if (SRA1_INCLUDE_GCV_PER_BAR && sra1_push_gcv(pe, bar_tick, channel, gcv_on)) {
            result = SMF_ERR_MEMORY; goto done;
        }

        while (ctrl_idx < t->ctrl_count && t->ctrl_events[ctrl_idx].tick < bar_local + real_bar_ticks) {
            const stl_ctrl_event_t *ev = &t->ctrl_events[ctrl_idx];
            uint32_t tick = seg_tick + ev->tick;
            uint8_t status;

            if (ev->kind == STL_CTRL_PROGRAM_CHANGE) {
                carry->program = ev->data1;
                status = (uint8_t)(0xC0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, 0)) { result = SMF_ERR_MEMORY; goto done; }
            } else if (ev->kind == STL_CTRL_CONTROL_CHANGE) {
                if (ev->data1 == MIDI_CC_BANK_SELECT_MSB) carry->bank_msb = ev->data2;
                else if (ev->data1 == MIDI_CC_BANK_SELECT_LSB) carry->bank_lsb = ev->data2;
                else if (ev->data1 == MIDI_CC_VOLUME) carry->volume = ev->data2;
                else if (ev->data1 == MIDI_CC_PAN) carry->pan = ev->data2;
                else if (ev->data1 == MIDI_CC_EXPRESSION) carry->expression = ev->data2;
                status = (uint8_t)(0xB0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            } else {
                status = (uint8_t)(0xE0 | channel);
                if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
            }
            ctrl_idx++;
        }
    }
    /* Any leftover ctrl_events beyond target_ticks shouldn't normally
       occur (target_ticks already covers every part's own real content,
       by construction - see compute_segment_real_end()) but emitted
       defensively rather than silently dropped, same reasoning as
       emit_part_bars_sra1()'s own identical leftover loop. */
    for (; ctrl_idx < t->ctrl_count; ctrl_idx++) {
        const stl_ctrl_event_t *ev = &t->ctrl_events[ctrl_idx];
        uint32_t tick = seg_tick + ev->tick;
        uint8_t status;
        if (ev->kind == STL_CTRL_PROGRAM_CHANGE) {
            carry->program = ev->data1;
            status = (uint8_t)(0xC0 | channel);
            if (part_events_push(pe, tick, 0, status, ev->data1, 0)) { result = SMF_ERR_MEMORY; goto done; }
        } else if (ev->kind == STL_CTRL_CONTROL_CHANGE) {
            if (ev->data1 == MIDI_CC_BANK_SELECT_MSB) carry->bank_msb = ev->data2;
            else if (ev->data1 == MIDI_CC_BANK_SELECT_LSB) carry->bank_lsb = ev->data2;
            else if (ev->data1 == MIDI_CC_VOLUME) carry->volume = ev->data2;
            else if (ev->data1 == MIDI_CC_PAN) carry->pan = ev->data2;
            else if (ev->data1 == MIDI_CC_EXPRESSION) carry->expression = ev->data2;
            status = (uint8_t)(0xB0 | channel);
            if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
        } else {
            status = (uint8_t)(0xE0 | channel);
            if (part_events_push(pe, tick, 0, status, ev->data1, ev->data2)) { result = SMF_ERR_MEMORY; goto done; }
        }
    }

    {
        uint32_t seg_end = seg_tick + target_ticks;
        for (ni = 0; ni < t->note_count; ni++) {
            const stl_note_t *n = &t->notes[ni];
            uint32_t onset = seg_tick + n->tick;
            uint32_t off_tick;

            /* Same rule as emit_one_segment()'s identical note loop (see
               its comment): a note whose own onset is already past this
               segment's length is dropped entirely; a note that starts
               in time but whose gate would carry its Off past the
               boundary gets its Off clipped to the boundary instead. */
            if (onset >= seg_end) continue;
            off_tick = onset + n->gate;
            if (off_tick > seg_end) off_tick = seg_end;

            if (part_events_push(pe, onset, 3, (uint8_t)(0x90 | channel), n->note, n->velocity)) {
                result = SMF_ERR_MEMORY; goto done;
            }
            if (part_events_push(pe, off_tick, 2, (uint8_t)(0x80 | channel), n->note, 64)) {
                result = SMF_ERR_MEMORY; goto done;
            }
        }
    }

done:
    return result;
}

/* Stage 1's per-segment emission: identical to emit_container_segments()'s
   inner body (see its header comment) - same full Basic/Advanced x
   Major/minor/seventh walkthrough - except, for a Main-type segment
   (arr == Original or Variation) ONLY:
   - a part whose own bars are fewer than this segment's (segment_bars,
     the max across parts) has its own note content repeated to fill the
     gap, since stl_sra1_check() already confirmed the gap is an exact
     multiple. Intro/Fill/Ending are NOT filled this
     way - stl_sra1_check() never validates their blank measure is a
     multiple of anything, so a non-Main part simply plays once and is
     left silent for the remainder, exactly like stage 0.
   - the segment is, on top of that, additionally looped as a whole to
     main_lcm bars rather than just its own segment_bars, so every one
     of MainA/B/C/D ends up exactly main_lcm bars long REGARDLESS OF
     CHORD - main_lcm here is the single GLOBAL LCM stl_sra1_check()
     folds all three chords' Main values into, by design
     choice - also pre-confirmed
     to divide evenly. */
/* Emits exactly one (arrangement, basic/advanced, chord) segment, if it
   has any content: the marker, every contributing part's events (via
   emit_part_bars_sra1()), and advances *current_tick - the per-segment
   body both emit_container_segments_sra1() loop shapes below share
   verbatim (container 1's existing STL_ARRANGEMENT_ORDER walk, and
   container 2's own "IntroC->EndingC->IntroD->EndingD->FillInE->Break"
   walk - see emit_container_segments_sra1()'s own comment). Returns
   SMF_OK even when the segment has no content (nothing to do). */
static smf_status_t emit_one_segment_sra1(const stl_slot_t *slots, const stl_track_t *tracks,
                                           const char *container_suffix, const uint32_t main_bars[4],
                                           smf_track_t *meta_track,
                                           part_events_t part_ev[STL_NUM_PARTS],
                                           int part_used[STL_NUM_PARTS],
                                           uint32_t *current_tick, uint32_t *last_marker_tick,
                                           sra1_patch_t carry[STL_NUM_PARTS],
                                           stl_arrangement_t arr, uint32_t advi, stl_chord_t chord,
                                           uint32_t real_bar_ticks) {
    int is_main = (arr == STL_ARR_ORIGINAL || arr == STL_ARR_VARIATION);
    int is_ending = (arr == STL_ARR_ENDING);
    /* SRA1_SEGMENT_LENGTH_FROM_REAL_CONTENT never applies to Main
       segments - see that macro's own comment: Main's declared_bars-
       based main_lcm folding/note-repeat mechanism is untouched. */
    int use_realbar = !is_main && SRA1_SEGMENT_LENGTH_FROM_REAL_CONTENT;
    int any_content;
    uint32_t segment_bars = compute_segment_bars(slots, tracks, arr, (int)advi, chord, &any_content);
    uint32_t target_bars = 0, target_ticks_nonmain = 0;
    uint32_t pi;
    if (!any_content) return SMF_OK;

    if (is_main) {
        int m_idx = stl_main_slot_index(arr, (int)advi);
        uint32_t mb = (main_bars && m_idx >= 0) ? main_bars[m_idx] : 0;
        target_bars = (mb > 0) ? mb
                      : real_bars_from_content_end(
                            compute_segment_real_end(slots, tracks, arr, (int)advi, chord),
                            real_bar_ticks);
    } else if (use_realbar) {
        uint32_t real_bars;
        if (is_ending) {
            /* All three chords share the longest chord's length, so the
               three copies come out the same size and none is cut short
               - see segment_real_bars_max_chord().  Intro and Fill keep
               each chord's own length; an Intro whose real length
               differs across chords is rejected outright by
               stl_sra1_check() instead. */
            real_bars = segment_real_bars_max_chord(slots, tracks, arr, (int)advi,
                                                     real_bar_ticks);
        } else {
            real_bars = real_bars_from_content_end(
                            compute_segment_real_end(slots, tracks, arr, (int)advi, chord),
                            real_bar_ticks);
        }
        target_ticks_nonmain = real_bars * real_bar_ticks;
    } else {
        target_bars = segment_bars;
    }

    {
        char label[64];
        uint32_t delta;
        snprintf(label, sizeof(label), "%s%s (%s)%s", stl_arrangement_name(arr),
                 advi ? " Advanced" : "", stl_chord_name(chord), container_suffix);
        delta = *current_tick - *last_marker_tick;
        smf_track_add_meta(meta_track, delta, SMF_META_MARKER,
                            (const uint8_t *)label, (uint32_t)strlen(label));
        *last_marker_tick = *current_tick;
    }

    for (pi = 0; pi < STL_NUM_PARTS; pi++) {
        uint32_t nr = encode_slot_index((stl_part_t)pi, arr, (int)advi, chord);
        int track_index = slots[nr].track_index;
        const stl_track_t *t;
        uint8_t channel;
        uint32_t part_bars;
        smf_status_t st;

        if (track_index < 0) continue;
        t = &tracks[track_index];
        channel = channel_for_part_sra1((stl_part_t)pi);
        part_used[pi] = 1;
        part_bars = is_main ? track_real_bars(t, real_bar_ticks) : track_bars(t);

        if (use_realbar) {
            st = emit_part_bars_sra1_realbar(t, channel, *current_tick, target_ticks_nonmain,
                                              real_bar_ticks, &part_ev[pi], &carry[pi]);
        } else {
            st = emit_part_bars_sra1(t, channel, *current_tick, part_bars, target_bars,
                                      is_main, is_main ? real_bar_ticks : STL_BAR_TICKS,
                                      &part_ev[pi], &carry[pi]);
        }
        if (st != SMF_OK) return st;
    }

    *current_tick += use_realbar ? target_ticks_nonmain
                                  : target_bars * (is_main ? real_bar_ticks : STL_BAR_TICKS);
    return SMF_OK;
}

/* container2 selects which of two walk orders this call uses - both
   produce the exact same KIND of output (marker + part events per
   segment, via emit_one_segment_sra1() above), only the ORDER segments
   are visited in differs:
   - container2 == 0 (the primary container): STL_ARRANGEMENT_ORDER's
     Intro->Original->Fill->Variation->Variation->Fill->Original->Ending
     walk, chord as the middle loop (so each chord gets its own full run
     of all 6 types before the next chord starts) - unchanged from
     before this function had a container2 parameter at all; this shape
     is what the 18-slot "SRA 節奏格式" metadata's own IntroA/MainA/
     FillInA/.../EndingB order (slots 1-12) already matches exactly.
   - container2 == 1: container 2 never has Main-type (Original/
     Variation) content at all.
     By design: "IntroC->EndingC
     (x3 和弦) -> IntroD->EndingD (x3 和弦) -> FillInE (x3 和弦) ->
     Break (x3 和弦)" - i.e. Intro+Ending interleaved per chord for
     Basic, then the same for Advanced, THEN (as a separate trailing
     phase) Fill->Variation for every chord, THEN Fill->Original for
     every chord (the Fill phase loops both advi values for generality,
     even though container 2 never populates its Advanced axis with Fill
     content, so in practice only the advi==0 pass emits anything
     there). This ordering is used ONLY for
     container 2's own call - container 1's walk above is completely
     unaffected. */
static smf_status_t emit_container_segments_sra1(const stl_slot_t *slots, const stl_track_t *tracks,
                                                   const char *container_suffix, const uint32_t main_bars[4],
                                                   int container2,
                                                   smf_track_t *meta_track,
                                                   part_events_t part_ev[STL_NUM_PARTS],
                                                   int part_used[STL_NUM_PARTS],
                                                   uint32_t *current_tick, uint32_t *last_marker_tick,
                                                   uint32_t real_bar_ticks) {
    sra1_patch_t carry[STL_NUM_PARTS];
    uint32_t ai, advi, ci, pi;
    smf_status_t st;

    for (pi = 0; pi < STL_NUM_PARTS; pi++) {
        carry[pi].program = -1;
        carry[pi].bank_msb = -1;
        carry[pi].bank_lsb = -1;
        carry[pi].volume = 100; /* GM default - see SRA1_REFRESH_VOLUME_PER_BAR's comment */
        carry[pi].pan = 64;     /* GM default (center) - see SRA1_REFRESH_PAN_PER_BAR's comment */
        carry[pi].expression = 127; /* GM default (wide open) - see SRA1_REFRESH_EXPRESSION_PER_BAR's comment */
    }

    if (!container2) {
        for (advi = 0; advi < 2; advi++) {
            for (ci = 0; ci < STL_CHORD_ORDER_COUNT; ci++) {
                stl_chord_t chord = STL_CHORD_ORDER[ci];
                for (ai = 0; ai < STL_ARRANGEMENT_ORDER_COUNT; ai++) {
                    stl_arrangement_t arr = STL_ARRANGEMENT_ORDER[ai];
                    st = emit_one_segment_sra1(slots, tracks, container_suffix, main_bars, meta_track,
                                                part_ev, part_used, current_tick, last_marker_tick,
                                                carry, arr, advi, chord, real_bar_ticks);
                    if (st != SMF_OK) return st;
                }
            }
        }
        return SMF_OK;
    }

    /* container2's own order - see this function's header comment. */
    for (advi = 0; advi < 2; advi++) {
        for (ci = 0; ci < STL_CHORD_ORDER_COUNT; ci++) {
            stl_chord_t chord = STL_CHORD_ORDER[ci];
            st = emit_one_segment_sra1(slots, tracks, container_suffix, main_bars, meta_track,
                                        part_ev, part_used, current_tick, last_marker_tick,
                                        carry, STL_ARR_INTRO, advi, chord, real_bar_ticks);
            if (st != SMF_OK) return st;
            st = emit_one_segment_sra1(slots, tracks, container_suffix, main_bars, meta_track,
                                        part_ev, part_used, current_tick, last_marker_tick,
                                        carry, STL_ARR_ENDING, advi, chord, real_bar_ticks);
            if (st != SMF_OK) return st;
        }
    }
    for (ai = 0; ai < 2; ai++) {
        stl_arrangement_t arr = (ai == 0) ? STL_ARR_FILL_TO_VAR : STL_ARR_FILL_TO_ORIG;
        for (advi = 0; advi < 2; advi++) {
            for (ci = 0; ci < STL_CHORD_ORDER_COUNT; ci++) {
                stl_chord_t chord = STL_CHORD_ORDER[ci];
                st = emit_one_segment_sra1(slots, tracks, container_suffix, main_bars, meta_track,
                                            part_ev, part_used, current_tick, last_marker_tick,
                                            carry, arr, advi, chord, real_bar_ticks);
                if (st != SMF_OK) return st;
            }
        }
    }
    return SMF_OK;
}

static smf_t *stl_to_smf_impl(const stl_file_t *stl, smf_status_t *out_status,
                               const stl_chord_t *chord_order, uint32_t chord_order_count,
                               int is_sra0) {
    smf_t *smf;
    smf_track_t *meta_track;
    part_events_t part_ev[STL_NUM_PARTS];
    int part_used[STL_NUM_PARTS];
    /* last_marker_tick stays 0 (that's where stl_build_header()'s own
       tick-0 Tempo/Time Signature/track-name events left meta_track's
       write position). By design, --sra 0
       (is_sra0=1, passed by stl_to_smf_sra()) now behaves exactly like
       --sra 1/2 for PAD_LEADING_BLANK_BAR's own one-bar lead-in (see
       that macro's own comment and stl_to_smf_sra1()'s identical pair
       of variables, which this mirrors exactly) - stl_to_smf() (no
       --sra flag, is_sra0=0) never pads, regardless of this macro's
       value, so current_tick simply starts at 0 for that caller. */
    uint32_t current_tick;
    uint32_t last_marker_tick = 0;
    uint32_t pi;
    smf_status_t st = SMF_OK;

    if (!stl) { if (out_status) *out_status = SMF_ERR_ARG; return NULL; }
    current_tick = (is_sra0 && PAD_LEADING_BLANK_BAR) ? stl_real_bar_ticks(stl) : 0;

    memset(part_ev, 0, sizeof(part_ev));
    for (pi = 0; pi < STL_NUM_PARTS; pi++) part_used[pi] = 0;

    smf = smf_new(1, smf_division_ppqn(STL_PPQN));
    if (!smf) { if (out_status) *out_status = SMF_ERR_MEMORY; return NULL; }

    meta_track = stl_build_header(stl, smf);
    if (!meta_track) { smf_free(smf); if (out_status) *out_status = SMF_ERR_MEMORY; return NULL; }

    /* Walk every (basic/advanced, chord, arrangement) combination in fixed
       playback order: basic before advanced; within each, Major then minor
       then seventh; within each of those, the full Intro..Ending
       arrangement sequence. Each one that has real data in at least one
       part becomes one segment: every contributing part's Program Change /
       CC / notes are placed starting at current_tick (always bar-aligned -
       it only ever advances by a whole number of STL_BAR_TICKS, or, if
       SRA0_SEGMENT_LENGTH_FROM_REAL_CONTENT, a whole number of this
       file's own real bars - see that macro's own comment), and
       current_tick then advances by the longest contributing part's bar
       count (or this segment's own real content length, rounded up to a
       real bar), so the next segment starts right after. A second
       container (see stl.h), if present, gets its own full walkthrough
       appended right after the primary one's, picking up current_tick/
       last_marker_tick where the first left off. */
    {
        uint32_t real_bar_ticks = stl_real_bar_ticks(stl);
        st = emit_container_segments(stl->slots, stl->tracks, "", 0, meta_track,
                                      part_ev, part_used, &current_tick, &last_marker_tick,
                                      chord_order, chord_order_count, real_bar_ticks);
        if (st != SMF_OK) goto done;
        if (stl->has_variation2) {
            st = emit_container_segments(stl->slots2, stl->tracks2, " [2]", is_sra0,
                                          meta_track, part_ev, part_used, &current_tick, &last_marker_tick,
                                          chord_order, chord_order_count, real_bar_ticks);
            if (st != SMF_OK) goto done;
        }
    }

    smf_track_add_end_of_track(meta_track, current_tick - last_marker_tick);

    st = stl_finish_tracks(smf, part_ev, part_used);

done:
    for (pi = 0; pi < STL_NUM_PARTS; pi++) free(part_ev[pi].events);
    if (st != SMF_OK) { smf_free(smf); smf = NULL; }
    if (out_status) *out_status = st;
    return smf;
}

smf_t *stl_to_smf(const stl_file_t *stl, smf_status_t *out_status) {
    return stl_to_smf_impl(stl, out_status, STL_CHORD_ORDER, STL_CHORD_ORDER_COUNT, 0);
}

/* "SRA 節奏格式" stage 0: the same walkthrough stl_to_smf() already
   produces (see STL_ARRANGEMENT_ORDER/emit_container_segments above) -
   full Major/minor/seventh chord loop kept, since the SRA skeleton
   itself is defined with "x3 種和弦" and .STL genuinely has 3 distinct
   chord variants to show (unlike .STY, which only has one native chord
   and needs sty_to_smf_sra1() to artificially triple it just to match
   this same skeleton shape). This
   function exists at all only to label the walkthrough as explicitly
   "this is SRA stage 0" for side-by-side comparison with .STY's; its
   output is otherwise identical to stl_to_smf()'s EXCEPT for container 2
   (has_variation2 files only), where this function's own call passes
   sra_container2_order=1 - by design that
   --sra 0 already reflect the 18-slot "SRA 節奏格式" skeleton's own
   IntroC->EndingC->IntroD->EndingD->FillInE->Break grouping for container
   2, same as --sra 1 (see emit_container_segments()'s own comment) -
   stl_to_smf() (no --sra flag) deliberately keeps container 2 on the
   plain STL_ARRANGEMENT_ORDER walk, since it never claimed to represent
   the "SRA 節奏格式" skeleton at all. Returns NULL on error (check
   *out_status). */
smf_t *stl_to_smf_sra(const stl_file_t *stl, smf_status_t *out_status) {
    return stl_to_smf_impl(stl, out_status, STL_CHORD_ORDER, STL_CHORD_ORDER_COUNT, 1);
}

/* User-requested metadata block: a single Sequencer-Specific meta event (FF 7F - the one meta
   event type SMF itself reserves for arbitrary application-defined data,
   so no other software misreads it as text/lyrics/markers), tagged with
   ASCII "SRA" (3 bytes) so a reader can find it by searching for that
   literal substring, followed by 21 big-endian 16-bit values (42 bytes,
   45 total with the tag): Tempo(BPM), note value per beat (e.g. 4 for a
   quarter note), beats per bar, then the 18-segment "SRA 節奏格式"
   skeleton's own bar count in each of these in order - 0 if that slot
   has no content at all:
     IntroA, MainA, FillInA, MainB, FillInB, EndingA,
     IntroB, MainC, FillInC, MainD, FillInD, EndingB,
     IntroC, EndingC, IntroD, EndingD, FillInE, Break. This is placed at tick 0,
   alongside stl_build_header()'s own Tempo/Time Signature/track-name
   events (untouched by PAD_LEADING_BLANK_BAR, by
   choice - see that macro's comment) - entirely outside the per-bar
   fill mechanisms above (SRA1_REFRESH_PATCH_PER_BAR etc. only ever
   touch MIDI channel-voice messages on the per-part tracks, never a
   meta event on meta_track), so it can never be duplicated, mutated, or
   suppressed by any of them. --sra 1 only - stl_to_smf()/stl_to_smf_sra()
   are untouched, since the whole "18 個區段" premise (every chord
   validated consistent, Main already folded to one global LCM) only
   holds once stl_sra1_check() has passed. */
typedef struct {
    stl_arrangement_t arr;
    int advanced;
    int container2;    /* 0 = primary slots/tracks, 1 = slots2/tracks2 */
    int kind;           /* 0 = Intro/Ending (same bars+presence every
                            chord - stl_sra1_check() rule 4), 1 = Fill
                            (<=1 bar, presence may differ per chord - 1
                            if ANY chord has it, else 0), 2 = Main
                            (folded to main_lcm whenever ANY chord has
                            content, else 0) */
} stl_sra1_slot_t;

static const stl_sra1_slot_t STL_SRA1_SLOTS[18] = {
    { STL_ARR_INTRO,        0, 0, 0 }, /* IntroA  */
    { STL_ARR_ORIGINAL,     0, 0, 2 }, /* MainA   */
    { STL_ARR_FILL_TO_VAR,  0, 0, 1 }, /* FillInA */
    { STL_ARR_VARIATION,    0, 0, 2 }, /* MainB   */
    { STL_ARR_FILL_TO_ORIG, 0, 0, 1 }, /* FillInB */
    { STL_ARR_ENDING,       0, 0, 0 }, /* EndingA */
    { STL_ARR_INTRO,        1, 0, 0 }, /* IntroB  */
    { STL_ARR_ORIGINAL,     1, 0, 2 }, /* MainC   */
    { STL_ARR_FILL_TO_VAR,  1, 0, 1 }, /* FillInC */
    { STL_ARR_VARIATION,    1, 0, 2 }, /* MainD   */
    { STL_ARR_FILL_TO_ORIG, 1, 0, 1 }, /* FillInD */
    { STL_ARR_ENDING,       1, 0, 0 }, /* EndingB */
    { STL_ARR_INTRO,        0, 1, 0 }, /* IntroC  */
    { STL_ARR_ENDING,       0, 1, 0 }, /* EndingC */
    { STL_ARR_INTRO,        1, 1, 0 }, /* IntroD  */
    { STL_ARR_ENDING,       1, 1, 0 }, /* EndingD */
    { STL_ARR_FILL_TO_VAR,  0, 1, 1 }, /* FillInE */
    { STL_ARR_FILL_TO_ORIG, 0, 1, 1 }  /* Break   */
};

/* Returns this slot's own bar count in REAL bar units (real_bar_ticks),
   for metadata reporting purposes only - by design
   requirement that the metadata's 18 values describe the same "how many
   real bars" quantity consistently, matching what emit_one_segment_sra1()
   (kind 0/1, non-Main) actually emits exactly. main_lcm (kind 2, Main) is
   now ITSELF already a real bar count (see stl_sra1_check()'s own LCM-
   folding comment - Main's repeat grid steps in real_bar_ticks, not
   STL_BAR_TICKS), so no unit conversion is needed here at all any more:
   whatever main_lcm says is exactly how many real bars this Main slot
   spans, by construction. */
static uint16_t stl_sra1_slot_bars(const stl_file_t *stl, const stl_sra1_slot_t *slot,
                                    const uint32_t main_bars[4], uint32_t real_bar_ticks) {
    const stl_slot_t *slots = slot->container2 ? stl->slots2 : stl->slots;
    const stl_track_t *tracks = slot->container2 ? stl->tracks2 : stl->tracks;
    int ci;

    if (slot->container2 && !stl->has_variation2) return 0;

    if (slot->kind == 2) {
        int m_idx = stl_main_slot_index(slot->arr, slot->advanced);
        return (m_idx >= 0) ? (uint16_t)main_bars[m_idx] : 0;
    }

    if (slot->kind == 0) {
        /* Intro/Ending: presence is identical across all 3 chords
           (stl_sra1_check()'s rule 4), so any one chord (Major) suffices
           for presence.  The bar count must be the same value
           emit_one_segment_sra1() lays the segment out at - the longest
           of the three chords, via the shared
           segment_real_bars_max_chord().  (For Intro the three are equal
           anyway: stl_sra1_check() now rejects a file where they are
           not.) */
        int any;
        compute_segment_bars(slots, tracks, slot->arr, slot->advanced, STL_CHORD_MAJOR, &any);
        if (!any) return 0;
        return (uint16_t)segment_real_bars_max_chord(slots, tracks, slot->arr,
                                                      slot->advanced, real_bar_ticks);
    }

    /* Fill (kind 1): presence can differ per chord, so check all three -
       real bar count from whichever chord's own real content end (the
       first one found, same "any" loop shape as before). */
    for (ci = 0; ci < (int)STL_CHORD_ORDER_COUNT; ci++) {
        int any;
        compute_segment_bars(slots, tracks, slot->arr, slot->advanced, STL_CHORD_ORDER[ci], &any);
        if (any) {
            uint32_t content_end = compute_segment_real_end(slots, tracks, slot->arr, slot->advanced,
                                                              STL_CHORD_ORDER[ci]);
            return (uint16_t)real_bars_from_content_end(content_end, real_bar_ticks);
        }
    }
    return 0;
}

/* Builds and appends the metadata block described above. Returns 0 on
   success. */
/* Human-readable names for STL_SRA1_SLOTS' own 18 entries, same fixed
   order - see stl_sra1_write_metadata()'s own comment for why a second,
   plain-text rendering of the same 18 values is also written alongside
   the FF 7F binary one. */
static const char *const STL_SRA1_SLOT_NAMES[18] = {
    "IntroA", "MainA", "FillInA", "MainB", "FillInB", "EndingA",
    "IntroB", "MainC", "FillInC", "MainD", "FillInD", "EndingB",
    "IntroC", "EndingC", "IntroD", "EndingD", "FillInE", "Break"
};

static int stl_sra1_write_metadata(const stl_file_t *stl, smf_track_t *meta_track, const uint32_t main_bars[4]) {
    uint8_t payload[3 + 21 * 2];
    int bpm = stl_tempo_bpm(stl->tempo_divisor);
    int beat_note_value = 1 << stl->time_sig_den_pow2[0];
    int beats_per_bar = stl->time_sig_num[0];
    uint32_t real_bar_ticks = stl_real_bar_ticks(stl);
    int i;

    payload[0] = 'S'; payload[1] = 'R'; payload[2] = 'A';
    payload[3] = (uint8_t)((unsigned)bpm >> 8);            payload[4] = (uint8_t)bpm;
    payload[5] = (uint8_t)((unsigned)beat_note_value >> 8); payload[6] = (uint8_t)beat_note_value;
    payload[7] = (uint8_t)((unsigned)beats_per_bar >> 8);   payload[8] = (uint8_t)beats_per_bar;
    for (i = 0; i < 18; i++) {
        uint16_t bars = stl_sra1_slot_bars(stl, &STL_SRA1_SLOTS[i], main_bars, real_bar_ticks);
        payload[9 + i * 2]     = (uint8_t)(bars >> 8);
        payload[9 + i * 2 + 1] = (uint8_t)bars;
    }
    if (smf_track_add_meta(meta_track, 0, SMF_META_SEQUENCER_SPECIFIC,
                            payload, (uint32_t)sizeof(payload)) != SMF_OK) {
        return -1;
    }

    /* User-requested: mainstream DAWs show no way to inspect a raw FF 7F
       Sequencer-Specific event's payload, making the block above
       impossible to verify without a dedicated tool (like this
       project's own sradump.c). A Text meta-event (FF 01) is readable
       in nearly every DAW's event list/inspector (unlike Marker, FF 06,
       which would otherwise clutter the marker/timeline ruler with a
       non-playback-position entry) - this writes the exact same 18
       values as human-readable text, at the same tick (0), right after
       the binary event above, purely for manual inspection; nothing
       in this codebase ever reads it back. */
    {
        char text[512];
        int len = snprintf(text, sizeof(text), "SRA tempo=%dbpm note=%d beats=%d",
                            bpm, beat_note_value, beats_per_bar);
        for (i = 0; i < 18 && len > 0 && (size_t)len < sizeof(text); i++) {
            uint16_t bars = stl_sra1_slot_bars(stl, &STL_SRA1_SLOTS[i], main_bars, real_bar_ticks);
            len += snprintf(text + len, sizeof(text) - (size_t)len, " %s=%u",
                             STL_SRA1_SLOT_NAMES[i], (unsigned)bars);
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

/* "SRA 節奏格式" stage 1: builds on stage 0 (same row order, full
   Major/minor/seventh chord loop kept - stage 0's own code,
   stl_to_smf_sra()/emit_container_segments, is untouched) and adds:
     1. within a Main segment ONLY, a part whose own declared bars are
        fewer than its segment's is filled by repeating ITS OWN earlier
        bars, wherever the gap is an exact multiple (the blank-measure
        mechanism) - Intro/Fill/Ending are
        never filled this way, since their blank measure's multiple
        relationship is never validated (see point 3);
     2. MainA/B/C/D are additionally expanded to a single GLOBAL LCM
        folded across all three chords (12 values, not 4 - per the
        by design),
        each looped as a whole so every Main segment in the output is
        the same length regardless of chord;
     3. the whole file is rejected (STL_ERR_IRREGULAR, no partial output)
        if any Fill-type segment is >1 bar, the Main LCM is >16, any
        Main segment's blank measure isn't an exact multiple, or
        IntroA/B/C/D or EndingA/B/C/D disagrees in bar count (or in
        presence) between the three chords - checked across all three
        chords - see stl_sra1_check()
        節 + Main 最小公倍數 >16 + Main 空白非倍數" union/intersection
        table (19 known files that would hit this, under the original
        single-chord check) and "使用者要求...Intro/Ending 跨和弦一致性"
        section. Returns NULL on error (check *out_status, a
        stl_status_t here - NOT the
        smf_status_t stl_to_smf()/stl_to_smf_sra() use, since this function's
        distinguishing failure mode is STL-specific, not an SMF-writing
        problem). */
smf_t *stl_to_smf_sra1(const stl_file_t *stl, stl_status_t *out_status) {
    smf_t *smf;
    smf_track_t *meta_track;
    part_events_t part_ev[STL_NUM_PARTS];
    int part_used[STL_NUM_PARTS];
    /* PAD_LEADING_BLANK_BAR's one-bar lead-in applies HERE (--sra 1/2) -
       see that macro's own comment for why stl_to_smf_impl() (no --sra
       flag, --sra 0) no longer shares this. stl_real_bar_ticks(), not
       STL_BAR_TICKS - see stl_real_bar_ticks()'s own comment for why
       the lead-in itself must be one REAL bar (360 ticks for 3/4/6/8),
       not the format's fixed 480-tick unit. */
    uint32_t current_tick = PAD_LEADING_BLANK_BAR ? stl_real_bar_ticks(stl) : 0;
    uint32_t last_marker_tick = 0;
    uint32_t pi, main_bars[4] = { 0, 0, 0, 0 };
    smf_status_t st = SMF_OK;
    stl_status_t status = STL_OK;

    if (!stl) { if (out_status) *out_status = STL_ERR_ARG; return NULL; }
    if (!stl_sra1_check(stl, main_bars)) {
        if (out_status) *out_status = STL_ERR_IRREGULAR;
        return NULL;
    }

    memset(part_ev, 0, sizeof(part_ev));
    for (pi = 0; pi < STL_NUM_PARTS; pi++) part_used[pi] = 0;

    smf = smf_new(1, smf_division_ppqn(STL_PPQN));
    if (!smf) { if (out_status) *out_status = STL_ERR_MEMORY; return NULL; }

    meta_track = stl_build_header(stl, smf);
    if (!meta_track) { smf_free(smf); if (out_status) *out_status = STL_ERR_MEMORY; return NULL; }
    if (stl_sra1_write_metadata(stl, meta_track, main_bars)) {
        smf_free(smf); if (out_status) *out_status = STL_ERR_MEMORY; return NULL;
    }

    {
        uint32_t real_bar_ticks = stl_real_bar_ticks(stl);
        st = emit_container_segments_sra1(stl->slots, stl->tracks, "", main_bars, 0, meta_track,
                                           part_ev, part_used, &current_tick, &last_marker_tick,
                                           real_bar_ticks);
        if (st != SMF_OK) { status = STL_ERR_MEMORY; goto done; }
        if (stl->has_variation2) {
            /* Main-type content never appears in container two (see
               STL_SRA_MAIN_SLOTS above), so its own segments never qualify
               as "is_main" and main_bars is irrelevant to this call - passed
               as NULL for clarity. */
            st = emit_container_segments_sra1(stl->slots2, stl->tracks2, " [2]", NULL, 1, meta_track,
                                               part_ev, part_used, &current_tick, &last_marker_tick,
                                               real_bar_ticks);
            if (st != SMF_OK) { status = STL_ERR_MEMORY; goto done; }
        }
    }

    smf_track_add_end_of_track(meta_track, current_tick - last_marker_tick);

    st = stl_finish_tracks(smf, part_ev, part_used);
    if (st != SMF_OK) status = STL_ERR_MEMORY;

done:
    for (pi = 0; pi < STL_NUM_PARTS; pi++) free(part_ev[pi].events);
    if (status != STL_OK) { smf_free(smf); smf = NULL; }
    if (out_status) *out_status = status;
    return smf;
}

/* ------------------------------------------------------------------ */
/* GCV report (stl2mid --gcv)                                           */
/* ------------------------------------------------------------------ */

/* Display width of a UTF-8 string, counting the East Asian Wide/
   Fullwidth ranges as two columns so the report's tables line up in a
   terminal.  Deliberately NOT shared with sty.c's identical helper -
   each converter keeps its own copy, like the MIDI_CC_* defines above.

   The report text itself is written as literal UTF-8 rather than hex
   escapes: a \x escape swallows every following hex digit, so a string
   like "...\xe3\x80\x82ACV" silently becomes a different character. */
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

stl_status_t stl_write_gcv_report(const stl_file_t *stl,
                                   const char *source_name,
                                   const char *mid_name,
                                   const char *out_path) {
    static const stl_part_t ACC_PARTS[] = {
        STL_PART_AC1, STL_PART_AC2, STL_PART_AC3,
        STL_PART_AC4, STL_PART_AC5, STL_PART_AC6
    };
    const size_t NPART = sizeof(ACC_PARTS) / sizeof(ACC_PARTS[0]);
    FILE *f;
    size_t pi;

    if (!stl || !out_path) return STL_ERR_ARG;
    if (!(f = fopen(out_path, "wb"))) return STL_ERR_IO;

    fputs("SRA GCV 明細 — 含完整原始來源值\n", f);
    gcv_rule(f, '=', 78);
    fprintf(f, "風格     : %s\n", stl->name);
    if (source_name) fprintf(f, "來源     : %s\n", source_name);
    if (mid_name)    fprintf(f, "轉換結果 : %s\n", mid_name);
    fputs("格式     : Roland .STL\n\n", f);
    fputs("GCV 來源值 : ACV (Adaptive Chord Voicing) 事件，b1 == 0x8A 的 6-byte 記錄。\n", f);
    fputs("             記錄欄位：r0=delta  r1=0x8A  r2=軌 tag  r3/r4/r5=payload（未解碼）\n", f);
    fputs("             轉換器只用「這一軌有沒有 ACV 事件」決定 GCV：\n", f);
    fprintf(f, "                 acv_count > 0  -> %s (CC110=%u)\n",
            (STL_SUSTAIN_TRANSITION_MODE == MIDI_CC_SRA_GCV_HOLD)
                ? "Hold / 同音保留" : "Retrig / 重新發音",
            (unsigned)STL_SUSTAIN_TRANSITION_MODE);
    fputs("                 acv_count == 0 -> Off (CC110=0)\n", f);
    fputs("             下表的「原始 ACV 記錄」是未經任何處理的完整 6 bytes。\n", f);
    fputs("GCV 狀態   = Hold (CC110=64 同音保留) / Retr (CC110=127 重新發音) / Off。\n\n", f);

    fputs("逐區段明細\n", f);
    gcv_rule(f, '-', 78);
    gcv_pad(f, "部位", 7);  gcv_pad(f, "ch", 5);   gcv_pad(f, "區段", 32);
    gcv_pad(f, "和弦", 7);  gcv_pad(f, "小節", 6); gcv_pad(f, "音符", 6);
    gcv_pad(f, "ACV", 5);   gcv_pad(f, "GCV", 5);
    fputs("原始 ACV 記錄 (tick: r0 r1 r2 r3 r4 r5)\n", f);

    for (pi = 0; pi < NPART; pi++) {
        stl_part_t part = ACC_PARTS[pi];
        unsigned outch = channel_for_part_sra1(part);
        char pname[8], buf[64];
        uint32_t i, seen = 0;

        snprintf(pname, sizeof(pname), "ACC%d", (int)(pi + 1));
        /* Both containers: a 4-variation style keeps its extra material
           in tracks2 (see stl.h), and stl2mid's own listing prints both,
           so the report must too. */
        for (i = 0; i < stl->track_count + stl->track_count2; i++) {
            int c2 = (i >= stl->track_count);
            const stl_track_t *t = c2 ? &stl->tracks2[i - stl->track_count]
                                      : &stl->tracks[i];
            uint32_t a;

            if (t->part != part) continue;
            seen++;
            gcv_pad(f, pname, 7);
            snprintf(buf, sizeof(buf), "%u", outch);            gcv_pad(f, buf, 5);
            snprintf(buf, sizeof(buf), "%s%s%s", stl_arrangement_name(t->arrangement),
                     t->advanced ? " Advanced" : "",
                     c2 ? " [2]" : "");                         gcv_pad(f, buf, 32);
            gcv_pad(f, stl_chord_name(t->chord), 7);
            snprintf(buf, sizeof(buf), "%d", t->declared_bars); gcv_pad(f, buf, 6);
            snprintf(buf, sizeof(buf), "%u", (unsigned)t->note_count); gcv_pad(f, buf, 6);
            snprintf(buf, sizeof(buf), "%u", (unsigned)t->acv_count);  gcv_pad(f, buf, 5);
            gcv_pad(f, (t->acv_count > 0)
                       ? ((STL_SUSTAIN_TRANSITION_MODE == MIDI_CC_SRA_GCV_HOLD)
                              ? "Hold" : "Retr")
                       : "Off", 5);
            if (t->acv_count == 0) {
                fputs("（無）\n", f);
            } else {
                for (a = 0; a < t->acv_count; a++) {
                    const stl_acv_event_t *e = &t->acv_events[a];
                    if (a) fprintf(f, "%*s", 73, "");
                    fprintf(f, "%u: %02X 8A %02X %02X %02X %02X\n",
                            (unsigned)e->tick, e->b0, e->b2, e->b3, e->b4, e->b5);
                }
            }
        }
        if (seen == 0) {
            gcv_pad(f, pname, 7);
            snprintf(buf, sizeof(buf), "%u", outch); gcv_pad(f, buf, 5);
            fputs("—  此部位在本風格中沒有任何內容\n", f);
        }
    }

    fputs("\n彙總（逐部位的區段數）\n", f);
    gcv_rule(f, '-', 78);
    gcv_pad(f, "部位", 7); gcv_pad(f, "ch", 5);
    gcv_pad(f, "GCV On", 10); gcv_pad(f, "GCV Off", 10);
    fputs("結論\n", f);
    for (pi = 0; pi < NPART; pi++) {
        stl_part_t part = ACC_PARTS[pi];
        char pname[8], buf[16];
        uint32_t i, on = 0, off = 0;

        snprintf(pname, sizeof(pname), "ACC%d", (int)(pi + 1));
        for (i = 0; i < stl->track_count + stl->track_count2; i++) {
            const stl_track_t *t = (i >= stl->track_count)
                                 ? &stl->tracks2[i - stl->track_count]
                                 : &stl->tracks[i];
            if (t->part != part) continue;
            if (t->acv_count > 0) on++; else off++;
        }
        gcv_pad(f, pname, 7);
        snprintf(buf, sizeof(buf), "%u", channel_for_part_sra1(part)); gcv_pad(f, buf, 5);
        if (on + off == 0) {
            gcv_pad(f, "-", 10); gcv_pad(f, "-", 10);
            fputs("此部位無內容\n", f);
            continue;
        }
        snprintf(buf, sizeof(buf), "%u", (unsigned)on);  gcv_pad(f, buf, 10);
        snprintf(buf, sizeof(buf), "%u", (unsigned)off); gcv_pad(f, buf, 10);
        fputs(on && !off ? "全部 On\n" : (off && !on ? "全部 Off\n" : "逐區段不同\n"), f);
    }

    fputs("\n註：SRA 引擎會完整載入全部 18 區段（預設優先使用第 2 組 IntroB / MainC /\n", f);
    fputs("    FillInC / MainD / FillInD / EndingB，並可即時切換至其他區段）。若上表為\n", f);
    fputs("    「逐區段不同」，實際播放時的行為取決於當下正在播放區段各自的 GCV，\n", f);
    fputs("    不是整個檔案的多數決。\n", f);

    if (ferror(f)) { fclose(f); return STL_ERR_IO; }
    return fclose(f) == 0 ? STL_OK : STL_ERR_IO;
}
