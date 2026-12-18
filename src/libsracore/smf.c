/*
 * smf.c - Standard MIDI File (SMF) reader/writer library
 *
 * See smf.h for the public API and references to the spec sections that
 * drove each design decision. Comments below cite "RP001 p.N" for the
 * MMA "Standard MIDI Files 1.0" specification page each rule comes from.
 */
#include "smf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Largest value a variable-length quantity can hold (RP001 p.2: "The
   largest number which is allowed is 0FFFFFFF so that the variable-
   length representation must fit in 32 bits"). */
#define SMF_VARLEN_MAX 0x0FFFFFFFu

/* ==================================================================== */
/* Small helpers                                                         */
/* ==================================================================== */

/* Number of MIDI data bytes for a channel voice status (RP001 p.6 says
   "<MIDI event> is any MIDI channel message"; the per-status data byte
   counts below are standard MIDI 1.0 channel voice message layout, the
   base protocol the SMF spec builds on). Returns 0 for any status that
   is not a channel voice message (0xF0-0xFF, or below 0x80). */
static uint8_t midi_data_len(uint8_t status) {
    switch (status & 0xF0) {
        case 0x80: /* Note Off */
        case 0x90: /* Note On */
        case 0xA0: /* Polyphonic Key Pressure */
        case 0xB0: /* Control Change */
        case 0xE0: /* Pitch Bend */
            return 2;
        case 0xC0: /* Program Change */
        case 0xD0: /* Channel Pressure */
            return 1;
        default:
            return 0;
    }
}

/* ==================================================================== */
/* Growable byte buffer, used while serializing                          */
/* ==================================================================== */

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} wbuf_t;

static void wbuf_init(wbuf_t *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static int wbuf_reserve(wbuf_t *b, size_t extra) {
    size_t needed = b->len + extra;
    size_t newcap;
    uint8_t *p;

    if (needed <= b->cap) return 0;

    newcap = b->cap ? b->cap * 2 : 256;
    while (newcap < needed) newcap *= 2;

    p = realloc(b->data, newcap);
    if (!p) return -1;
    b->data = p;
    b->cap = newcap;
    return 0;
}

static int wbuf_put_u8(wbuf_t *b, uint8_t v) {
    if (wbuf_reserve(b, 1)) return -1;
    b->data[b->len++] = v;
    return 0;
}

static int wbuf_put_u16(wbuf_t *b, uint16_t v) {
    if (wbuf_reserve(b, 2)) return -1;
    b->data[b->len++] = (uint8_t)(v >> 8);
    b->data[b->len++] = (uint8_t)(v);
    return 0;
}

static int wbuf_put_u32(wbuf_t *b, uint32_t v) {
    if (wbuf_reserve(b, 4)) return -1;
    b->data[b->len++] = (uint8_t)(v >> 24);
    b->data[b->len++] = (uint8_t)(v >> 16);
    b->data[b->len++] = (uint8_t)(v >> 8);
    b->data[b->len++] = (uint8_t)(v);
    return 0;
}

static int wbuf_put_bytes(wbuf_t *b, const uint8_t *p, size_t n) {
    if (n == 0) return 0;
    if (wbuf_reserve(b, n)) return -1;
    memcpy(b->data + b->len, p, n);
    b->len += n;
    return 0;
}

/* Encodes a variable-length quantity per RP001 p.2: 7 bits per byte,
   most significant group first, every byte but the last has bit 7 set.
   Caller must ensure value <= SMF_VARLEN_MAX. */
static int wbuf_put_varlen(wbuf_t *b, uint32_t value) {
    uint8_t groups[4];
    int n = 0;
    uint32_t v = value;

    groups[n++] = (uint8_t)(v & 0x7F);
    v >>= 7;
    while (v > 0) {
        groups[n++] = (uint8_t)((v & 0x7F) | 0x80);
        v >>= 7;
    }
    /* groups[] holds 7-bit groups least-significant first; the wire
       format wants most-significant first, so emit in reverse. */
    while (n > 0) {
        n--;
        if (wbuf_put_u8(b, groups[n])) return -1;
    }
    return 0;
}

/* ==================================================================== */
/* Byte-buffer reader, used while parsing                                */
/* ==================================================================== */

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
    int error;
} reader_t;

static uint8_t rd_u8(reader_t *r) {
    if (r->error || r->pos >= r->len) {
        r->error = 1;
        return 0;
    }
    return r->buf[r->pos++];
}

static uint16_t rd_u16(reader_t *r) {
    uint16_t hi = rd_u8(r);
    uint16_t lo = rd_u8(r);
    return (uint16_t)((hi << 8) | lo);
}

static uint32_t rd_u32(reader_t *r) {
    uint32_t b0 = rd_u8(r);
    uint32_t b1 = rd_u8(r);
    uint32_t b2 = rd_u8(r);
    uint32_t b3 = rd_u8(r);
    return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
}

/* Decodes a variable-length quantity (RP001 p.2). A value needing a 5th
   continuation byte would exceed SMF_VARLEN_MAX, which the spec states
   is the largest legal value, so that case is reported as malformed. */
static uint32_t rd_varlen(reader_t *r) {
    uint32_t value = 0;
    int i;
    for (i = 0; i < 4; i++) {
        uint8_t c = rd_u8(r);
        if (r->error) return 0;
        value = (value << 7) | (uint32_t)(c & 0x7F);
        if (!(c & 0x80)) return value;
    }
    r->error = 1;
    return 0;
}

/* Returns a pointer into the reader's buffer for n raw bytes, advancing
   pos past them, or NULL (with r->error set) if that would run past the
   end of the buffer. */
static const uint8_t *rd_bytes(reader_t *r, uint32_t n) {
    const uint8_t *p;
    if (r->error) return NULL;
    if ((size_t)n > r->len - r->pos) {
        r->error = 1;
        return NULL;
    }
    p = r->buf + r->pos;
    r->pos += n;
    return p;
}

/* ==================================================================== */
/* smf_strerror                                                          */
/* ==================================================================== */

const char *smf_strerror(smf_status_t code) {
    switch (code) {
        case SMF_OK:         return "success";
        case SMF_ERR_ARG:    return "invalid argument";
        case SMF_ERR_MEMORY: return "memory allocation failure";
        case SMF_ERR_IO:     return "file I/O error";
        case SMF_ERR_FORMAT: return "malformed or non-conforming SMF data";
        case SMF_ERR_RANGE:  return "value exceeds representable range";
        default:             return "unknown error";
    }
}

/* ==================================================================== */
/* Division helpers (RP001 p.4, "Header Chunks")                         */
/* ==================================================================== */

uint16_t smf_division_ppqn(uint16_t ticks_per_quarter_note) {
    return (uint16_t)(ticks_per_quarter_note & 0x7FFF);
}

uint16_t smf_division_smpte(int8_t smpte_fps, uint8_t ticks_per_frame) {
    uint16_t fps_byte = (uint16_t)((uint8_t)smpte_fps);
    return (uint16_t)(0x8000u | (fps_byte << 8) | ticks_per_frame);
}

int smf_division_is_smpte(uint16_t division) {
    return (division & 0x8000u) != 0;
}

uint16_t smf_division_get_ppqn(uint16_t division) {
    return (uint16_t)(division & 0x7FFFu);
}

int8_t smf_division_get_smpte_fps(uint16_t division) {
    return (int8_t)((division >> 8) & 0xFFu);
}

uint8_t smf_division_get_ticks_per_frame(uint16_t division) {
    return (uint8_t)(division & 0xFFu);
}

/* ==================================================================== */
/* Construction / destruction                                            */
/* ==================================================================== */

smf_t *smf_new(uint16_t format, uint16_t division) {
    smf_t *smf;

    if (format > 2) return NULL;

    smf = malloc(sizeof(*smf));
    if (!smf) return NULL;

    smf->format = format;
    smf->division = division;
    smf->tracks = NULL;
    smf->ntrks = 0;
    smf->track_capacity = 0;
    return smf;
}

void smf_free(smf_t *smf) {
    uint32_t t;

    if (!smf) return;

    for (t = 0; t < smf->ntrks; t++) {
        smf_track_t *tr = smf->tracks[t];
        if (tr) {
            uint32_t i;
            for (i = 0; i < tr->count; i++) {
                free(tr->events[i].ext_data);
            }
            free(tr->events);
            free(tr);
        }
    }
    free(smf->tracks);
    free(smf);
}

smf_track_t *smf_add_track(smf_t *smf) {
    smf_track_t *tr;

    if (!smf) return NULL;

    if (smf->ntrks + 1 > smf->track_capacity) {
        uint32_t newcap = smf->track_capacity ? smf->track_capacity * 2 : 4;
        /* array of pointers: each element genuinely is smf_track_t*, so
           sizeof(smf_track_t*) here is intentional, not a sizeof(ptr) slip */
        smf_track_t **p = realloc(smf->tracks, (size_t)newcap * sizeof(smf_track_t *));
        if (!p) return NULL;
        smf->tracks = p;
        smf->track_capacity = newcap;
    }

    tr = malloc(sizeof(*tr));
    if (!tr) return NULL;
    tr->events = NULL;
    tr->count = 0;
    tr->capacity = 0;

    smf->tracks[smf->ntrks++] = tr;
    return tr;
}

static smf_status_t track_reserve_events(smf_track_t *track, uint32_t extra) {
    uint32_t needed = track->count + extra;
    uint32_t newcap;
    smf_event_t *p;

    if (needed <= track->capacity) return SMF_OK;

    newcap = track->capacity ? track->capacity * 2 : 16;
    while (newcap < needed) newcap *= 2;

    p = realloc(track->events, (size_t)newcap * sizeof(*p));
    if (!p) return SMF_ERR_MEMORY;
    track->events = p;
    track->capacity = newcap;
    return SMF_OK;
}

static smf_status_t track_push_event(smf_track_t *track, const smf_event_t *ev) {
    smf_status_t st = track_reserve_events(track, 1);
    if (st != SMF_OK) return st;
    track->events[track->count++] = *ev;
    return SMF_OK;
}

smf_status_t smf_track_add_midi(smf_track_t *track, uint32_t delta_time,
                                 uint8_t status, uint8_t data1, uint8_t data2) {
    smf_event_t ev;
    uint8_t dlen;

    if (!track) return SMF_ERR_ARG;
    if (status < 0x80 || status > 0xEF) return SMF_ERR_ARG;
    if (delta_time > SMF_VARLEN_MAX) return SMF_ERR_RANGE;
    if (data1 > 0x7F) return SMF_ERR_ARG;

    dlen = midi_data_len(status);
    if (dlen == 0) return SMF_ERR_ARG;
    if (dlen == 2 && data2 > 0x7F) return SMF_ERR_ARG;

    memset(&ev, 0, sizeof(ev));
    ev.delta_time = delta_time;
    ev.kind = SMF_EVENT_MIDI;
    ev.status = status;
    ev.data[0] = data1;
    ev.data[1] = data2;
    ev.data_len = dlen;

    return track_push_event(track, &ev);
}

smf_status_t smf_track_add_sysex(smf_track_t *track, uint32_t delta_time,
                                  int is_escape, const uint8_t *data, uint32_t len) {
    smf_event_t ev;
    uint8_t *copy = NULL;
    smf_status_t st;

    if (!track) return SMF_ERR_ARG;
    if (delta_time > SMF_VARLEN_MAX) return SMF_ERR_RANGE;
    if (len > SMF_VARLEN_MAX) return SMF_ERR_RANGE;
    if (len > 0 && !data) return SMF_ERR_ARG;

    if (len > 0) {
        copy = malloc(len);
        if (!copy) return SMF_ERR_MEMORY;
        memcpy(copy, data, len);
    }

    memset(&ev, 0, sizeof(ev));
    ev.delta_time = delta_time;
    ev.kind = SMF_EVENT_SYSEX;
    ev.status = is_escape ? 0xF7 : 0xF0;
    ev.ext_data = copy;
    ev.ext_len = len;

    st = track_push_event(track, &ev);
    if (st != SMF_OK) free(copy);
    return st;
}

smf_status_t smf_track_add_meta(smf_track_t *track, uint32_t delta_time,
                                 uint8_t meta_type, const uint8_t *data, uint32_t len) {
    smf_event_t ev;
    uint8_t *copy = NULL;
    smf_status_t st;

    if (!track) return SMF_ERR_ARG;
    /* RP001 p.7: "an event type byte (which is always less than 128)" */
    if (meta_type > 0x7F) return SMF_ERR_ARG;
    if (delta_time > SMF_VARLEN_MAX) return SMF_ERR_RANGE;
    if (len > SMF_VARLEN_MAX) return SMF_ERR_RANGE;
    if (len > 0 && !data) return SMF_ERR_ARG;

    if (len > 0) {
        copy = malloc(len);
        if (!copy) return SMF_ERR_MEMORY;
        memcpy(copy, data, len);
    }

    memset(&ev, 0, sizeof(ev));
    ev.delta_time = delta_time;
    ev.kind = SMF_EVENT_META;
    ev.status = 0xFF;
    ev.meta_type = meta_type;
    ev.ext_data = copy;
    ev.ext_len = len;

    st = track_push_event(track, &ev);
    if (st != SMF_OK) free(copy);
    return st;
}

smf_status_t smf_track_add_end_of_track(smf_track_t *track, uint32_t delta_time) {
    return smf_track_add_meta(track, delta_time, SMF_META_END_OF_TRACK, NULL, 0);
}

/* ==================================================================== */
/* Format conversion                                                      */
/* ==================================================================== */

/* One event's position in the merge: its recomputed absolute tick, a
   global insertion-order counter (see smf_to_format0()'s own comment for
   why this - not track/event index pairs - is the simplest sufficient
   tie-break), and the event itself (borrowed from the input smf_t, never
   freed through this pointer). */
typedef struct {
    uint32_t tick;
    uint32_t order;
    const smf_event_t *ev;
} merge_entry_t;

static int merge_entry_cmp(const void *a, const void *b) {
    const merge_entry_t *ea = a, *eb = b;
    if (ea->tick != eb->tick) return ea->tick < eb->tick ? -1 : 1;
    if (ea->order != eb->order) return ea->order < eb->order ? -1 : 1;
    return 0;
}

smf_t *smf_to_format0(const smf_t *in, smf_status_t *out_status) {
    smf_t *out;
    smf_track_t *merged;
    merge_entry_t *entries;
    uint32_t total, order, ti, i, k;
    uint32_t last_tick, max_eot_tick = 0;
    smf_status_t status = SMF_OK;

    if (!in) { if (out_status) *out_status = SMF_ERR_ARG; return NULL; }

    total = 0;
    for (ti = 0; ti < in->ntrks; ti++) {
        const smf_track_t *t = in->tracks[ti];
        for (i = 0; i < t->count; i++) {
            if (t->events[i].kind == SMF_EVENT_META && t->events[i].meta_type == SMF_META_END_OF_TRACK)
                continue;
            total++;
        }
    }

    entries = total ? malloc((size_t)total * sizeof(merge_entry_t)) : NULL;
    if (total && !entries) { if (out_status) *out_status = SMF_ERR_MEMORY; return NULL; }

    order = 0;
    k = 0;
    for (ti = 0; ti < in->ntrks; ti++) {
        const smf_track_t *t = in->tracks[ti];
        uint32_t abs_tick = 0;
        for (i = 0; i < t->count; i++) {
            abs_tick += t->events[i].delta_time;
            if (t->events[i].kind == SMF_EVENT_META && t->events[i].meta_type == SMF_META_END_OF_TRACK) {
                if (abs_tick > max_eot_tick) max_eot_tick = abs_tick;
                order++; /* keep the counter in lockstep with the original
                            per-track event sequence even though this one
                            is skipped - harmless either way, just tidier */
                continue;
            }
            entries[k].tick = abs_tick;
            entries[k].order = order++;
            entries[k].ev = &t->events[i];
            k++;
        }
    }

    qsort(entries, total, sizeof(merge_entry_t), merge_entry_cmp);

    out = smf_new(0, in->division);
    if (!out) { free(entries); if (out_status) *out_status = SMF_ERR_MEMORY; return NULL; }
    merged = smf_add_track(out);
    if (!merged) { free(entries); smf_free(out); if (out_status) *out_status = SMF_ERR_MEMORY; return NULL; }

    last_tick = 0;
    for (k = 0; k < total; k++) {
        const smf_event_t *e = entries[k].ev;
        uint32_t delta = entries[k].tick - last_tick;

        if (e->kind == SMF_EVENT_MIDI) {
            status = smf_track_add_midi(merged, delta, e->status, e->data[0], e->data[1]);
        } else if (e->kind == SMF_EVENT_SYSEX) {
            status = smf_track_add_sysex(merged, delta, e->status == 0xF7, e->ext_data, e->ext_len);
        } else {
            status = smf_track_add_meta(merged, delta, e->meta_type, e->ext_data, e->ext_len);
        }
        if (status != SMF_OK) { free(entries); smf_free(out); if (out_status) *out_status = status; return NULL; }
        last_tick = entries[k].tick;
    }
    free(entries);

    status = smf_track_add_end_of_track(merged,
                                          max_eot_tick > last_tick ? max_eot_tick - last_tick : 0);
    if (status != SMF_OK) { smf_free(out); if (out_status) *out_status = status; return NULL; }

    if (out_status) *out_status = SMF_OK;
    return out;
}

/* ==================================================================== */
/* Saving                                                                 */
/* ==================================================================== */

/* Serializes one track's events into an MTrk chunk's data (without the
   "MTrk" tag or length word). Implements running status (RP001 p.6:
   "status bytes of MIDI channel messages may be omitted if the
   preceding event is a MIDI channel message with the same status" -
   "Sysex events and meta-events cancel any running status"). Appends
   an End of Track meta-event if the track doesn't already end with one
   (RP001 p.9: "This event is not optional"). */
static smf_status_t serialize_track(const smf_track_t *track, wbuf_t *out) {
    wbuf_t buf;
    uint8_t running_status = 0;
    uint32_t i;
    int last_is_eot;

    wbuf_init(&buf);

    for (i = 0; i < track->count; i++) {
        const smf_event_t *ev = &track->events[i];

        if (ev->delta_time > SMF_VARLEN_MAX) { free(buf.data); return SMF_ERR_RANGE; }
        if (wbuf_put_varlen(&buf, ev->delta_time)) { free(buf.data); return SMF_ERR_MEMORY; }

        switch (ev->kind) {
            case SMF_EVENT_MIDI: {
                uint8_t expected_len = midi_data_len(ev->status);
                if (expected_len == 0 || ev->data_len != expected_len) {
                    free(buf.data);
                    return SMF_ERR_ARG;
                }
                if (ev->status != running_status) {
                    if (wbuf_put_u8(&buf, ev->status)) { free(buf.data); return SMF_ERR_MEMORY; }
                    running_status = ev->status;
                }
                if (wbuf_put_bytes(&buf, ev->data, ev->data_len)) { free(buf.data); return SMF_ERR_MEMORY; }
                break;
            }
            case SMF_EVENT_SYSEX: {
                if (ev->status != 0xF0 && ev->status != 0xF7) { free(buf.data); return SMF_ERR_ARG; }
                if (ev->ext_len > SMF_VARLEN_MAX) { free(buf.data); return SMF_ERR_RANGE; }
                if (wbuf_put_u8(&buf, ev->status)) { free(buf.data); return SMF_ERR_MEMORY; }
                if (wbuf_put_varlen(&buf, ev->ext_len)) { free(buf.data); return SMF_ERR_MEMORY; }
                if (wbuf_put_bytes(&buf, ev->ext_data, ev->ext_len)) { free(buf.data); return SMF_ERR_MEMORY; }
                running_status = 0;
                break;
            }
            case SMF_EVENT_META: {
                if (ev->ext_len > SMF_VARLEN_MAX) { free(buf.data); return SMF_ERR_RANGE; }
                if (wbuf_put_u8(&buf, 0xFF)) { free(buf.data); return SMF_ERR_MEMORY; }
                if (wbuf_put_u8(&buf, ev->meta_type)) { free(buf.data); return SMF_ERR_MEMORY; }
                if (wbuf_put_varlen(&buf, ev->ext_len)) { free(buf.data); return SMF_ERR_MEMORY; }
                if (wbuf_put_bytes(&buf, ev->ext_data, ev->ext_len)) { free(buf.data); return SMF_ERR_MEMORY; }
                running_status = 0;
                break;
            }
            default:
                free(buf.data);
                return SMF_ERR_ARG;
        }
    }

    last_is_eot = track->count > 0 &&
                  track->events[track->count - 1].kind == SMF_EVENT_META &&
                  track->events[track->count - 1].meta_type == SMF_META_END_OF_TRACK;

    if (!last_is_eot) {
        if (wbuf_put_varlen(&buf, 0)) { free(buf.data); return SMF_ERR_MEMORY; }
        if (wbuf_put_u8(&buf, 0xFF)) { free(buf.data); return SMF_ERR_MEMORY; }
        if (wbuf_put_u8(&buf, SMF_META_END_OF_TRACK)) { free(buf.data); return SMF_ERR_MEMORY; }
        if (wbuf_put_varlen(&buf, 0)) { free(buf.data); return SMF_ERR_MEMORY; }
    }

    *out = buf;
    return SMF_OK;
}

smf_status_t smf_save_memory(const smf_t *smf, uint8_t **out_buf, size_t *out_len) {
    wbuf_t file;
    uint32_t t;

    if (!smf || !out_buf || !out_len) return SMF_ERR_ARG;
    /* RP001 p.4: "[ntrks] will always be 1 for a format 0 file." */
    if (smf->format == 0 && smf->ntrks != 1) return SMF_ERR_FORMAT;
    if (smf->ntrks > 0xFFFFu) return SMF_ERR_RANGE;

    wbuf_init(&file);

    if (wbuf_put_bytes(&file, (const uint8_t *)"MThd", 4)) goto oom;
    if (wbuf_put_u32(&file, 6)) goto oom;
    if (wbuf_put_u16(&file, smf->format)) goto oom;
    if (wbuf_put_u16(&file, (uint16_t)smf->ntrks)) goto oom;
    if (wbuf_put_u16(&file, smf->division)) goto oom;

    for (t = 0; t < smf->ntrks; t++) {
        wbuf_t trackbuf;
        smf_status_t st = serialize_track(smf->tracks[t], &trackbuf);
        if (st != SMF_OK) { free(file.data); return st; }

        if (wbuf_put_bytes(&file, (const uint8_t *)"MTrk", 4)) { free(trackbuf.data); goto oom; }
        if (wbuf_put_u32(&file, (uint32_t)trackbuf.len)) { free(trackbuf.data); goto oom; }
        if (wbuf_put_bytes(&file, trackbuf.data, trackbuf.len)) { free(trackbuf.data); goto oom; }
        free(trackbuf.data);
    }

    *out_buf = file.data;
    *out_len = file.len;
    return SMF_OK;

oom:
    free(file.data);
    return SMF_ERR_MEMORY;
}

smf_status_t smf_save_file(const smf_t *smf, const char *path) {
    uint8_t *buf = NULL;
    size_t len = 0;
    size_t written;
    FILE *f;
    smf_status_t st = smf_save_memory(smf, &buf, &len);
    if (st != SMF_OK) return st;

    f = fopen(path, "wb");
    if (!f) { free(buf); return SMF_ERR_IO; }

    written = fwrite(buf, 1, len, f);
    fclose(f);
    free(buf);

    if (written != len) return SMF_ERR_IO;
    return SMF_OK;
}

/* ==================================================================== */
/* Loading                                                                */
/* ==================================================================== */

/* Parses one MTrk chunk's data (chunk_len bytes starting at r->pos) into
   track, per RP001 p.5-7: <Track Chunk> = <MTrk event>+, where
   <MTrk event> = <delta-time> <event> and <event> is a MIDI channel
   message (with running status), a sysex event (F0/F7), or a
   meta-event (FF). */
static smf_status_t parse_track(reader_t *r, uint32_t chunk_len, smf_track_t *track) {
    size_t chunk_end = r->pos + chunk_len;
    uint8_t running_status = 0;

    if (chunk_end > r->len) return SMF_ERR_FORMAT;

    while (r->pos < chunk_end) {
        uint32_t delta;
        uint8_t peek;
        smf_event_t ev;
        smf_status_t st;

        delta = rd_varlen(r);
        if (r->error) return SMF_ERR_FORMAT;

        if (r->pos >= chunk_end) return SMF_ERR_FORMAT; /* truncated: delta with no event */
        peek = r->buf[r->pos];

        memset(&ev, 0, sizeof(ev));
        ev.delta_time = delta;

        if (peek & 0x80) {
            uint8_t status = rd_u8(r);
            if (r->error) return SMF_ERR_FORMAT;

            if (status == 0xFF) {
                uint8_t meta_type = rd_u8(r);
                uint32_t mlen = rd_varlen(r);
                const uint8_t *data;
                if (r->error) return SMF_ERR_FORMAT;
                data = rd_bytes(r, mlen);
                if (r->error) return SMF_ERR_FORMAT;

                ev.kind = SMF_EVENT_META;
                ev.status = 0xFF;
                ev.meta_type = meta_type;
                ev.ext_len = mlen;
                if (mlen > 0) {
                    ev.ext_data = malloc(mlen);
                    if (!ev.ext_data) return SMF_ERR_MEMORY;
                    memcpy(ev.ext_data, data, mlen);
                }
                running_status = 0; /* RP001 p.7 */
            } else if (status == 0xF0 || status == 0xF7) {
                uint32_t slen = rd_varlen(r);
                const uint8_t *data;
                if (r->error) return SMF_ERR_FORMAT;
                data = rd_bytes(r, slen);
                if (r->error) return SMF_ERR_FORMAT;

                ev.kind = SMF_EVENT_SYSEX;
                ev.status = status;
                ev.ext_len = slen;
                if (slen > 0) {
                    ev.ext_data = malloc(slen);
                    if (!ev.ext_data) return SMF_ERR_MEMORY;
                    memcpy(ev.ext_data, data, slen);
                }
                running_status = 0; /* RP001 p.7 */
            } else if (status >= 0x80 && status <= 0xEF) {
                uint8_t dlen = midi_data_len(status);
                const uint8_t *data = rd_bytes(r, dlen);
                if (r->error) return SMF_ERR_FORMAT;

                ev.kind = SMF_EVENT_MIDI;
                ev.status = status;
                ev.data_len = dlen;
                ev.data[0] = data[0];
                if (dlen == 2) ev.data[1] = data[1];
                running_status = status;
            } else {
                /* 0xF1-0xF6 / 0xF8-0xFE: not a status this spec defines
                   for use inside an MTrk event stream. */
                return SMF_ERR_FORMAT;
            }
        } else {
            /* High bit clear: running status in effect (RP001 p.6). The
               first event in a track must specify status explicitly, so
               running_status == 0 here means malformed input. */
            uint8_t dlen;
            const uint8_t *data;

            if (running_status == 0) return SMF_ERR_FORMAT;

            dlen = midi_data_len(running_status);
            data = rd_bytes(r, dlen);
            if (r->error) return SMF_ERR_FORMAT;

            ev.kind = SMF_EVENT_MIDI;
            ev.status = running_status;
            ev.data_len = dlen;
            ev.data[0] = data[0];
            if (dlen == 2) ev.data[1] = data[1];
        }

        st = track_push_event(track, &ev);
        if (st != SMF_OK) { free(ev.ext_data); return st; }
    }

    return (r->pos == chunk_end) ? SMF_OK : SMF_ERR_FORMAT;
}

smf_t *smf_load_memory(const uint8_t *buf, size_t len, smf_status_t *out_status) {
    reader_t r;
    smf_status_t status = SMF_OK;
    smf_t *smf = NULL;
    const uint8_t *hdr_type;
    uint32_t hdr_len;
    size_t hdr_data_start, consumed;
    uint16_t format, ntrks_field, division;

    r.buf = buf;
    r.len = len;
    r.pos = 0;
    r.error = 0;

    if (!buf) { status = SMF_ERR_ARG; goto done; }

    /* RP001 p.4: "<Header Chunk> = <chunk type> <length> <format> <ntrks> <division>",
       chunk type is the ASCII characters 'MThd'. */
    hdr_type = rd_bytes(&r, 4);
    if (r.error || memcmp(hdr_type, "MThd", 4) != 0) { status = SMF_ERR_FORMAT; goto done; }

    hdr_len = rd_u32(&r);
    if (r.error || hdr_len < 6) { status = SMF_ERR_FORMAT; goto done; }
    hdr_data_start = r.pos;

    format = rd_u16(&r);
    ntrks_field = rd_u16(&r);
    division = rd_u16(&r);
    if (r.error) { status = SMF_ERR_FORMAT; goto done; }
    (void)ntrks_field; /* informational only; see smf_load_memory doc comment */

    /* RP001 p.5: "it is important to read and honor the length, even if
       it is longer than 6" - skip any extra header bytes we don't know. */
    consumed = r.pos - hdr_data_start;
    if (hdr_len > consumed) {
        if (!rd_bytes(&r, (uint32_t)(hdr_len - consumed))) { status = SMF_ERR_FORMAT; goto done; }
    }

    if (format > 2) { status = SMF_ERR_FORMAT; goto done; }

    smf = smf_new(format, division);
    if (!smf) { status = SMF_ERR_MEMORY; goto done; }

    /* RP001 p.3: chunks after the header are read generically; unknown
       ("alien") chunk types are skipped ("Your programs should expect
       alien chunks and treat them as if they weren't there"). */
    while (r.pos + 8 <= r.len) {
        const uint8_t *chunk_type = rd_bytes(&r, 4);
        uint32_t chunk_len = rd_u32(&r);
        if (r.error) { status = SMF_ERR_FORMAT; goto done; }

        if (memcmp(chunk_type, "MTrk", 4) == 0) {
            smf_track_t *track = smf_add_track(smf);
            if (!track) { status = SMF_ERR_MEMORY; goto done; }
            status = parse_track(&r, chunk_len, track);
            if (status != SMF_OK) goto done;
        } else {
            if (chunk_len > 0 && !rd_bytes(&r, chunk_len)) { status = SMF_ERR_FORMAT; goto done; }
        }
    }

done:
    if (out_status) *out_status = status;
    if (status != SMF_OK && smf) { smf_free(smf); smf = NULL; }
    return smf;
}

smf_t *smf_load_file(const char *path, smf_status_t *out_status) {
    FILE *f;
    long size;
    uint8_t *buf;
    size_t rd;
    smf_t *smf;

    f = fopen(path, "rb");
    if (!f) { if (out_status) *out_status = SMF_ERR_IO; return NULL; }

    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        if (out_status) *out_status = SMF_ERR_IO;
        return NULL;
    }

    buf = size > 0 ? malloc((size_t)size) : NULL;
    if (size > 0 && !buf) {
        fclose(f);
        if (out_status) *out_status = SMF_ERR_MEMORY;
        return NULL;
    }

    rd = size > 0 ? fread(buf, 1, (size_t)size, f) : 0;
    fclose(f);
    if (rd != (size_t)size) {
        free(buf);
        if (out_status) *out_status = SMF_ERR_IO;
        return NULL;
    }

    smf = smf_load_memory(buf, (size_t)size, out_status);
    free(buf);
    return smf;
}
