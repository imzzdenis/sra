/*
 * smf.h - Standard MIDI File (SMF) reader/writer library
 *
 * Implements the file structure described in "Standard MIDI Files 1.0"
 * (MMA, RP001, revised February 1996): MThd/MTrk chunks, the three MIDI
 * File formats (0, 1, 2), variable-length quantities, running status,
 * System Exclusive events (F0/F7, including multi-packet form), and the
 * meta-events defined in the spec.
 *
 * A parsed file is held in memory as an smf_t containing an array of
 * smf_track_t, each holding an array of smf_event_t. Events are stored
 * fully expanded (no running status in memory - that is purely a wire
 * encoding optimization applied on write).
 */
#ifndef SMF_H
#define SMF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Status codes                                                        */
/* ------------------------------------------------------------------ */

typedef enum {
    SMF_OK         = 0,
    SMF_ERR_ARG    = -1, /* invalid argument passed to a function */
    SMF_ERR_MEMORY = -2, /* malloc/realloc failure */
    SMF_ERR_IO     = -3, /* file open/read/write failure */
    SMF_ERR_FORMAT = -4, /* input bytes do not conform to the SMF spec */
    SMF_ERR_RANGE  = -5  /* a value does not fit the on-disk representation
                            (e.g. a delta-time or length > 0x0FFFFFFF) */
} smf_status_t;

/* Human-readable description of a status code. Never returns NULL. */
const char *smf_strerror(smf_status_t code);

/* ------------------------------------------------------------------ */
/* Event model                                                         */
/* ------------------------------------------------------------------ */

typedef enum {
    SMF_EVENT_MIDI  = 0, /* channel voice message, status 0x80-0xEF   */
    SMF_EVENT_SYSEX = 1, /* system exclusive, status 0xF0 or 0xF7     */
    SMF_EVENT_META  = 2  /* meta-event, status 0xFF                  */
} smf_event_kind_t;

typedef struct {
    uint32_t delta_time;   /* ticks since the previous event in this track */
    smf_event_kind_t kind;

    /* --- valid when kind == SMF_EVENT_MIDI --- */
    uint8_t status;        /* 0x8n..0xEn, low nibble n is the channel (0-15) */
    uint8_t data[2];        /* data byte(s), each 0-127 */
    uint8_t data_len;       /* 1 (program change / channel pressure) or 2 */

    /* --- valid when kind == SMF_EVENT_SYSEX --- */
    /* status == 0xF0: a normal (or first-packet) sysex message.
       status == 0xF7: a continuation packet, or an "escape" carrying
       arbitrary bytes not otherwise legal in the stream.
       ext_data/ext_len hold exactly the bytes that follow the SMF
       length field - for a complete non-packetized message this
       INCLUDES the terminating 0xF7 byte, per the spec. */

    /* --- valid when kind == SMF_EVENT_META --- */
    uint8_t meta_type;      /* status is implicitly 0xFF; see meta type list below */

    /* --- valid when kind == SMF_EVENT_SYSEX or SMF_EVENT_META --- */
    uint8_t *ext_data;      /* heap-owned payload, ext_len bytes, NULL if ext_len == 0 */
    uint32_t ext_len;
} smf_event_t;

/* Standard meta-event type bytes (RP001, "Meta-Events" section) */
#define SMF_META_SEQUENCE_NUMBER   0x00
#define SMF_META_TEXT              0x01
#define SMF_META_COPYRIGHT         0x02
#define SMF_META_TRACK_NAME        0x03
#define SMF_META_INSTRUMENT_NAME   0x04
#define SMF_META_LYRIC             0x05
#define SMF_META_MARKER            0x06
#define SMF_META_CUE_POINT         0x07
#define SMF_META_CHANNEL_PREFIX    0x20
#define SMF_META_END_OF_TRACK      0x2F
#define SMF_META_SET_TEMPO         0x51
#define SMF_META_SMPTE_OFFSET      0x54
#define SMF_META_TIME_SIGNATURE    0x58
#define SMF_META_KEY_SIGNATURE     0x59
#define SMF_META_SEQUENCER_SPECIFIC 0x7F

/* Shared SRA stage 1/2 switch for stl2mid (stl.c) and sty2mid (sty.c):
   1 = align Main A/B/C/D to a single global LCM; 0 = keep each Main
   section's own length (stl.c still aligns the 3 chords within each Main). */
#ifndef SRA1_MAIN_LCM
#define SRA1_MAIN_LCM 1
#endif

/* ------------------------------------------------------------------ */
/* Track                                                                */
/* ------------------------------------------------------------------ */

typedef struct {
    smf_event_t *events; /* dynamic array, owned */
    uint32_t count;
    uint32_t capacity;
} smf_track_t;

/* ------------------------------------------------------------------ */
/* File                                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    uint16_t format;         /* 0, 1, or 2 - see spec "Formats 0, 1, and 2" */
    uint16_t division;       /* raw division word; use smf_division_* below */
    smf_track_t **tracks;    /* array of ntrks pointers to heap-allocated tracks.
                                 Tracks are individually allocated so a
                                 smf_track_t* returned by smf_add_track()
                                 stays valid across later smf_add_track() calls. */
    uint32_t ntrks;
    uint32_t track_capacity;
} smf_t;

/* ------------------------------------------------------------------ */
/* Division helpers (header chunk <division> word)                     */
/* ------------------------------------------------------------------ */

/* Metrical time: bit 15 clear, bits 14-0 = ticks per quarter-note. */
uint16_t smf_division_ppqn(uint16_t ticks_per_quarter_note);

/* Timecode-based: bit 15 set, bits 14-8 = negative SMPTE format
   (-24, -25, -29, or -30), bits 7-0 = ticks per frame. */
uint16_t smf_division_smpte(int8_t smpte_fps, uint8_t ticks_per_frame);

int      smf_division_is_smpte(uint16_t division);
uint16_t smf_division_get_ppqn(uint16_t division);           /* meaningful iff !is_smpte */
int8_t   smf_division_get_smpte_fps(uint16_t division);      /* meaningful iff is_smpte */
uint8_t  smf_division_get_ticks_per_frame(uint16_t division);/* meaningful iff is_smpte */

/* ------------------------------------------------------------------ */
/* Construction / destruction                                           */
/* ------------------------------------------------------------------ */

/* format must be 0, 1, or 2. Returns NULL on allocation failure or bad format. */
smf_t *smf_new(uint16_t format, uint16_t division);
void   smf_free(smf_t *smf);

/* Appends a new, empty track and returns a pointer to it (owned by smf,
   valid until smf_free(); stable across further smf_add_track() calls).
   Returns NULL on allocation failure. */
smf_track_t *smf_add_track(smf_t *smf);

/* Appends a MIDI channel message. status must be 0x80-0xEF (the channel
   is the low nibble). data1/data2 must each be 0-127; data2 is ignored
   for 1-data-byte statuses (0xC0-0xDF, program change / channel pressure). */
smf_status_t smf_track_add_midi(smf_track_t *track, uint32_t delta_time,
                                 uint8_t status, uint8_t data1, uint8_t data2);

/* Appends a sysex event. is_escape == 0 writes status 0xF0 (a normal or
   first-packet message: to be a complete transmittable message, data[]
   must end with 0xF7, per spec). is_escape != 0 writes status 0xF7 (a
   continuation packet, or an escape for arbitrary bytes). data/len may
   be NULL/0. The bytes are copied. */
smf_status_t smf_track_add_sysex(smf_track_t *track, uint32_t delta_time,
                                  int is_escape, const uint8_t *data, uint32_t len);

/* Appends a meta-event (status 0xFF implied). meta_type must be < 128.
   data/len may be NULL/0. The bytes are copied. */
smf_status_t smf_track_add_meta(smf_track_t *track, uint32_t delta_time,
                                 uint8_t meta_type, const uint8_t *data, uint32_t len);

/* Convenience for FF 2F 00 (End of Track). smf_save_* will also append
   this automatically to any track that doesn't already end with one,
   since the spec requires every track to end with it. */
smf_status_t smf_track_add_end_of_track(smf_track_t *track, uint32_t delta_time);

/* ------------------------------------------------------------------ */
/* Format conversion                                                     */
/* ------------------------------------------------------------------ */

/* Merges every track of `in` (format 0, 1, or 2) into a single new
   format-0 file: every event from every track is flattened into one
   list, each tagged with its own absolute tick (recomputed from that
   track's own delta_time chain) and a global insertion-order counter
   (tracks visited in their original 0..ntrks-1 order, each track's own
   events visited in their original order), then stably sorted by
   (tick, insertion-order) and re-emitted with freshly computed
   delta_time values into one track. The insertion-order tie-break means
   two events from the SAME original track never get reordered relative
   to each other (so any ordering invariant a caller already arranged
   within one track - e.g. a Program Change landing before a same-tick
   Note On - survives the merge untouched); two events from DIFFERENT
   tracks that land on the same tick are ordered by which track came
   first in `in`, which is an arbitrary but deterministic choice (no
   ordering relationship is assumed to matter between independent
   channels' events at the same tick). Each original track's own End of
   Track meta-event is dropped (format 0 needs exactly one, at the very
   end of the single merged track - added automatically). `in` is not
   modified or freed. Returns NULL on error (check *out_status). */
smf_t *smf_to_format0(const smf_t *in, smf_status_t *out_status);

/* ------------------------------------------------------------------ */
/* Loading (parse bytes into memory)                                    */
/* ------------------------------------------------------------------ */

/* Reads and parses an SMF file from disk. On failure returns NULL and,
   if out_status is non-NULL, stores the reason. */
smf_t *smf_load_file(const char *path, smf_status_t *out_status);

/* Parses an SMF file already held in memory. Unrecognized ("alien")
   chunks are skipped per spec. The header's ntrks field is informational
   only; the number of tracks actually loaded is the number of MTrk
   chunks found in the file. */
smf_t *smf_load_memory(const uint8_t *buf, size_t len, smf_status_t *out_status);

/* ------------------------------------------------------------------ */
/* Saving (serialize memory to bytes)                                    */
/* ------------------------------------------------------------------ */

/* Writes an SMF file to disk. */
smf_status_t smf_save_file(const smf_t *smf, const char *path);

/* Serializes to a freshly malloc'd buffer; caller must free(*out_buf). */
smf_status_t smf_save_memory(const smf_t *smf, uint8_t **out_buf, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* SMF_H */
