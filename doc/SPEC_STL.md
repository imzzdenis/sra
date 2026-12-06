# .STL Style/Pattern File Format

A reverse-engineered (not official) specification. Confidence varies by
field — see [Confidence Summary](#confidence-summary).

The reverse engineering was carried out against files produced by Roland's
own `StlConv.exe` and `StlConv3.exe` ("Style Converter" / "Style Converter
3") tools, and against those tools' manuals, which are the first-party
source for the arrangement playback order and the official part names.

Reference implementation: `libsracore/stl.h` / `libsracore/stl.c`.

## File Sub-Variants

Files written by different export eras, tools and brands all share the
exact same layout described below, but differ in two respects:

- **Which 2-byte magic opens a container** (see
  [File Header](#file-header-bytes-0-57)): `G8` and `EV` are both known.
  The two are internally identical in every respect — header layout, the
  three tables, sentinel-vs-special-record behaviour — consistent with a
  different brand licensing the same underlying format.
- **Which value marks an unused address-table slot** (see
  [Address Table](#address-table-offset-58-1593)). This is not a fixed
  constant: different export tools write different junk values there, and
  some write effectively arbitrary ones. A reader must therefore identify
  an unused slot by whether its address resolves to a valid special
  record at all, never by matching a list of known values — see
  [What index `nr` means](#what-index-nr-means).

Separately, a file may be TWO of these structures concatenated back to
back, to hold a 4-variation style — see
[Second Container](#second-container-4-variation-styles).

The style-name field is padded either with spaces or with NUL bytes;
both forms occur and the padding carries no meaning.

## File Header (bytes 0-57)

| Offset | Size | Field | Notes |
|---|---|---|---|
| 0-17 | 18 bytes | Style name | ASCII, padded with spaces or NUL bytes. Begins with a 2-character magic — `G8` or `EV`, structurally identical (see [File Sub-Variants](#file-sub-variants)) — followed by the human-readable style name. |
| 18 | 1 byte | `header_field_18` | Constant `120` (`0x78`). Meaning unresolved. |
| 19 | 1 byte | `header_field_19` | Constant `0`. Meaning unresolved. |
| 20-21 | 2 bytes | Tempo | Big-endian uint16 divisor — see [Tempo](#tempo). |
| 22-23 | 2 bytes (LE u16) | — | Constant `120` (`0x0078`). Not used; meaning unresolved. |
| 24-55 | 16 × 2 bytes | Time signatures | 16 `(nn, dd)` byte pairs, one per historical "section" slot. `nn`/`dd` follow the SMF Time Signature meta-event convention (`dd` is the denominator's power-of-two exponent). All 16 entries are identical within a given file — one style has one time signature throughout. |
| 56-57 | 2 bytes | Marker | Constant `00 03`. Purpose unresolved. |

## Address Table (offset 58-1593)

384 × `uint32` little-endian entries (`58 + 4×nr`, `nr` = 0..383). Entry
`nr` is either:

- A **sentinel** meaning "this slot is unused". **There is no fixed
  sentinel value.** Different export tools write different junk values
  here — `0x0A00418C`, `0x8C0A6F4C`, `0xFFFFFFFF`, `0x004227C8`,
  `0x0A0074AC`, `0x0A005788` and `0x50617520` are all known, and some
  tools write effectively arbitrary ones. A reader must therefore define
  a sentinel in the negative: an address is a sentinel whenever it does
  **not** resolve to a valid record — i.e. it is out of bounds, or the
  bytes it points at are not a valid special record (next bullet). This
  reader checks that condition directly rather than matching a list of
  observed values.
- A **byte offset** elsewhere in the file where a track's data begins (the
  record at that offset always has its 2nd byte's high bit set — see
  [Track Record Format](#track-record-format)).

### What index `nr` means

There are exactly 384 = 8 parts × 8 arrangement-codes × 2 (basic/advanced)
× 3 chord-types slots:

```
nr                = part * 48 + within            (within = 0..47)
chord_type        = within % 3
arrangement_group = within / 3                     (0..15)
advanced          = arrangement_group > 7
arrangement_code  = arrangement_group & 7           (0..7)
```

**part** (`nr / 48`):

| part | value |
|---|---|
| 0 | Drums |
| 1 | Bass |
| 2 | Ac1 |
| 3 | Ac2 |
| 4 | Ac3 |
| 5 | Ac4 |
| 6 | Ac5 |
| 7 | Ac6 |

Ac1-Ac6 are 6 general-purpose harmonic accompaniment parts (chord/pad/
phrase-type instruments); nothing in the file names them individually.

**arrangement_code** (0-7):

| code | name |
|---|---|
| 0 | Intro |
| 1 | Original (the "main" variation) |
| 2 | Variation |
| 3 | Variation2 *(see below)* |
| 4 | Fill → Original |
| 5 | Fill → Variation |
| 6 | Fill → Variation2 *(see below)* |
| 7 | Ending |

Codes 3 and 6 name a second variation and the fill leading into it,
following the naming pattern of codes 2 and 5. Where a file carries data
under either code, that data is byte-for-byte identical to the content
already at Variation / Fill→Variation respectively — either the
address-table entry points at the same byte offset, or a different offset
holds an exact duplicate. `stl_to_smf()` therefore omits codes 3 and 6
from its playback order: including them would only repeat content already
played. See [Second Container](#second-container-4-variation-styles) for
the actual 4-variation mechanism.

`advanced` (0/1) is a second, parallel set of arrangement codes 0-7.

**chord_type** (`nr % 3`): 0 = Major, 1 = minor, 2 = seventh (7th). Many
part/arrangement combinations use the identical address for all 3 chord
types (chord-invariant parts, e.g. drums); harmonic parts (bass, ac1-ac6)
usually have 3 distinct addresses.

### Declared Length Table (offset 1594-2361)

384 × `uint16` LE, immediately after the address table. The low byte of
entry `nr` encodes a declared length as `2×bars - 1` — so it is odd
whenever it decodes cleanly — where one "bar" is a **fixed 480-tick unit**
(4 beats at 120 PPQN), **independent of the file's own time signature**.
Decode as:

```
declared_bars = (low_byte + 1) / 2      (only when low_byte is odd)
```

A slot's actual note content fits within its declared length. The value is
usually identical across every slot sharing one physical track (one
declared length per arrangement section), **except** `Ending` arrangement
slots, which frequently declare a different length per part and
occasionally per chord type, matching those parts' genuinely different
note content length in that section.
The high byte is not explained by declared length alone (two chord-type
slots with the same low byte were seen with different high bytes) and is
left undecoded.

### Length Table (offset 2362-3129)

384 × `uint16` LE (`2362 + 2×nr`). Entry `nr` gives the byte length of the
track whose address is `address_table[nr]`, i.e. the track occupies
`[address_table[nr], address_table[nr] + length_table[nr])`.

Track data itself starts at file offset 3130 or later (the fixed header
plus all three 384-entry tables is exactly 3130 bytes: `58 + 4×384 +
2×384 + 2×384`).

## Second Container (4-Variation Styles)

**Some `.STL` files are two complete, independently-addressed instances of
everything above (header through length table, plus all the track data
they reference) placed back to back in one physical file, with no gap and
no leftover bytes.** The second one starts at whatever byte immediately
follows the highest `address + length` referenced anywhere in the first
one's tables, and re-begins with its own `G8` magic, its own (byte-for-byte
identical) header and time-signature table, and its own full set of
address/declared-length/length tables — all offsets inside it counted from
*its own* start, not the file's.

**Why this exists**: the format documents FOUR variations per division
(Intro/Main/Fill/Ending), not the two (Basic/Advanced) a single container
can represent. Rather than inventing a new on-disk layout for the extra
two, a second full container of the legacy shape is concatenated and the
4 variations are spread across *both* containers' Basic/Advanced axis —
2 variations per container.

**What the second container holds**:

- **Main-type content (`Original` / `Variation`) is always absent.**
- **Fill-type content may be present**, in the second container's Basic
  axis only. When it is, both `Fill->Variation` and `Fill->Original` are
  present together, never just one.
- Intro and Ending content is the second container's normal payload.

**What is not established**: a general rule mapping a specific variation
number (1-4) onto a (container, Basic/Advanced) pair. Equal-length
variations cannot be told apart by inspection.

`stl_to_smf()` appends a full second walkthrough of the second container's
content, when present, right after the primary one's, labelling every
segment marker and reusing the same part tracks, rather than claiming a
variation number it cannot determine. Segment labels get a trailing
`" [2]"` (e.g. `"Intro (Major) [2]"`) so the two containers' content stays
distinguishable in a sequencer.

The `--sra` CLI feature names the second container's two fill slots
`FillInE` / `Break`, by analogy with `.STY`'s own `Fill AB` / `Fill In BA`
("Break") sections. This is a naming convenience for that feature, not a
confirmed Roland term.

## Track Record Format

Each track (the bytes at `[address, address+length)`) is a run of 6-byte
records:

```
[ delta ][ b1 ][ tag ][ b3 ][ b4 ][ b5 ]
```

> **The single most important fact in this spec:** a record's `delta`
> places the tick of the **next** record, not its own — read the bullet
> below carefully, it is easy to get backwards.

- **`delta`** is read naively as "ticks since the previous record", but it's
  off by one record: a record's own delta does not place its own payload —
  it's the gap held **before the next record** takes effect. A record must
  be attributed at the tick accumulated from everything before it (its own
  delta not yet added); only afterwards does its own delta advance the
  running clock for whatever comes next — a plain `0x80` filler record
  included, since it carries no payload but still must advance the clock.
  One byte can only encode 0-255, so a true gap of 255+ ticks between two
  real events is spread across a chain of `0x80` filler records placed
  immediately **after** the real event whose forward gap they complete: as
  many `255`s as needed, the last carrying the remainder (or a further
  `255` if the gap is an exact multiple — never a trailing `0`).
  Getting this ordering backwards is invisible for any single small gap
  in isolation, but desyncs every later event once a gap of 255+ ticks
  appears anywhere in the track. **Every record consumes delta, not just
  notes**: Control Change and Pitch Bend records commonly appear in long
  runs interleaved with notes throughout a track's whole duration (a
  Modulation Wheel swell or a Pitch Bend sweep, say), not just a handful
  at the track's start.

- **`tag`** (byte 2) is constant across every record in one track (except
  the terminator — see below) and equals the `part` derived from the
  address-table index above.

- **If `b1 < 0x80`: a NOTE record.**
  - `b1` = MIDI note number (0-127).
  - `b3` = velocity (0-127), meaningful only on the record that starts a
    note (see the continuation mechanism below).
  - `b5` = gate length in ticks, 0-255 in any single record — but see
    below, since a note's TRUE duration can exceed this.
  - `b4` bit `0x80` ("continuation"): a note whose real gate exceeds 255
    ticks is split across a chain of records for the same note number:
    each one but the last has `b5 == 255` (saturated - "at least this
    long, more is coming"); the chain's final record has a real, non-255
    `b5` giving the true remainder. Bit `0x80` set implies `b5 == 255`
    and vice versa, so the bit is redundant with that condition - a
    decoder only needs to track, per note number, whether it's currently
    "open" (last-seen `b5 == 255`): a further record for that same note
    extends or closes it regardless of its own fields; a record for a note
    that ISN'T open always starts a new one. A continuation record's own `b3`
    is not meaningful velocity data (it varies while the chain's true
    velocity, from the record that opened it, stays fixed) and must be
    ignored, not clamped-and-kept. Reference implementation:
    `stl_note_t.gate` already holds the reconstructed total.
  - `b4` bits `0x40` and `0x08` appear on both head and continuation
    records, independent of bit `0x80`; undecoded.

- **`b1` otherwise dispatches to one of these**:

  | `b1` | Meaning | Fields |
  |---|---|---|
  | `0x8F` | End of track | `tag`/`b3`/`b4`/`b5` are not reliable, ignored |
  | `0xE5` | Program Change | `b4` = program number (General MIDI). Not always the first record nor exactly one per track — a mid-performance instrument change, timestamped like a note (see [MIDI Output Layout](#midi-output-layout)). `b3` is a small value (2, 3 or 4) not converted to anything; purpose unresolved (see [Confidence Summary](#confidence-summary)) |
  | `0xE6` | Control Change | `b4` = CC number, `b5` = value — including long smoothly-ramping runs (a real-time performance curve, not just initial patch setup) |
  | `0xEB` | Pitch Bend | `b4` = LSB, `b5` = MSB of the standard 14-bit value (0-16383, centre 8192); `b3` unused. Common |
  | `0xEA` | NRPN | `b3` = MSB, `b4` = LSB, `b5` = data value. Rare; recognized (to consume its delta) but not converted to any output event, since the target parameter isn't known |
  | `0x80` | Delta-continuation filler | Remaining fields always 0. Not an event of its own — no output event — but its delta must still be consumed to keep the running tick position correct for every later record (see `delta` above and [Confidence Summary](#confidence-summary)) |
  | `0x8A` | Adaptive Chord Voicing (ACV) | `b3`/`b4`/`b5` are always `0`/`0x80`/`0x80`. A real, named message type, not filler, but its payload is undecoded, so it converts to no MIDI output; unlike the other unconverted cases above, the **reader** records every occurrence (raw `b3`/`b4`/`b5`, tick-stamped) into the parsed track's event list rather than discarding it. Because all three payload bytes are constant, no byte can be a flag distinguishing instances — any meaning has to come from the event's presence, not a decoded value. It behaves as a track-level declaration rather than a scattered event: every occurrence sits at tick 0 of its own track, and a track's ACV presence is consistent across all three chord copies of the same segment. A track carrying ACV holds its notes far longer than one without, consistent with the name marking a sustained/pad-style passage — an association, not a decoded meaning |
  | any other `b1 ≥ 0x80` | (not observed) | Falls back to: Program Change if `b3 == 3`, else Control Change |

### Tempo

Offset 20-21 (see [File Header](#file-header-bytes-0-57)) is a big-endian
16-bit divisor `D`; `tempo_bpm = round(500000 / D)`. The resulting range
is roughly 55-212 BPM. The reference converter uses this value directly
(`stl_tempo_bpm()`).

### Ticks / division

The reference converter emits SMF with a division of **120 PPQN**
(`STL_PPQN`), treating the raw `delta`/`gate` values in the records as
being in that same unit directly (1:1, no scaling).

## MIDI Output Layout

The source format is a bank of interchangeable, mutually exclusive
patterns meant for live switching, not a linear song. The reference
converter (`stl_to_smf()`) flattens it into a linear "walkthrough" instead
of emitting one MIDI track per physical (part, arrangement, chord, basic/
advanced) combination:

- **One MIDI track per part** that has any real data (up to 8: Drums,
  Bass, Ac1-Ac6 — officially "Backing drums"/"Backing bass"/"Backing 1"
  through "Backing 6"; "Ac1"-"Ac6" is this document's own shorthand),
  plus a leading
  meta track (tempo/time signature/name and one Marker per segment). A
  part with no data anywhere in the file gets no track at all.
- Every `(basic/advanced, chord, arrangement)` combination with real data
  in at least one part is one **segment**, placed on a single shared
  timeline in this fixed, outermost-to-innermost order: `basic, advanced`
  × `Major, minor, seventh` × `Intro, Original, Fill->Variation, Variation,
  Fill->Original, Ending` (arrangement codes 3 and 6, "Variation2"/
  "Fill->Variation2", omitted — see
  [What index `nr` means](#what-index-nr-means)) — i.e. the complete
  basic/Major walkthrough plays first, then basic/minor, then
  basic/seventh, then the three advanced walkthroughs in the same chord
  order. Note this is the authored section order, **not** the
  arrangement-code numeric order, which would swap the two Fill sections.
  A combination with no data in any part is skipped entirely, leaving no
  gap.
- Each segment's length is the longest `declared_bars` among the parts
  contributing to it, so every segment starts exactly on a bar boundary
  (a whole multiple of the fixed 480-tick bar unit) and all parts stay
  aligned to each other segment-by-segment.
- A part whose own `declared_bars` is shorter than the segment's length
  plays its own recorded content **once**, then goes quiet for whatever is
  left of the segment. It is **not** looped to fill the remaining length:
  such a part's note content commonly overshoots its own declared length
  already, so repeating it would collide each repetition with the
  still-sounding tail of the one before.
- Each contributing part's Program Change / Control Change / Pitch Bend
  events are placed at their own recorded tick within the segment, same as
  notes — not all dumped at the segment's start, since the source data
  commonly interleaves them with notes throughout a track. A Program
  Change is only actually written when the program differs from this
  part's last one (from any earlier segment), to avoid redundant repeats.
- Channel assignment is fixed, not heuristic: Drums is always channel 10;
  every other part gets its own fixed channel.

## Confidence Summary

| Level | Field |
|---|---|
| **HIGH** | The six-arrangement-section playback order (`Intro, Original, Fill->Variation, Variation, Fill->Original, Ending`) and the official names for the Ac1-Ac6 parts (`Backing 1`-`Backing 6`). Both come from Roland's own "Style Converter" tool manual, a first-party source rather than a reverse-engineered inference. |
| **HIGH** | The 384-slot address/length table layout and the part/arrangement/chord-type decomposition of its index. |
| **HIGH** | Note number, Program Change, Control Change and Pitch Bend semantics, and the full `b1` event-type dispatch. |
| **HIGH** | The declared-length table at offset 1594: low byte = `2×bars-1` in a fixed 480-tick unit, independent of the file's own time signature. |
| **HIGH** | The `b4` bit-`0x80` continuation mechanism and the resulting merged note gate/velocity. Bit `0x80` set implies `b5 == 255`, and the converse holds too. |
| **HIGH** | That `delta` is consumed by every record, not just notes. Control Change and Pitch Bend runs are commonly interleaved with notes throughout a track, and dropping their deltas desyncs every later note. |
| **HIGH** | That a record's own delta places the **next** record, not itself: a record is attributed at the tick accumulated from everything before it, and only afterwards does its own delta — plus any `0x80` filler chain immediately following — advance the clock. Getting this backwards desyncs every event after the first gap of 255+ ticks anywhere in a track. |
| **HIGH** | The offset 20-21 tempo formula: `tempo_bpm = round(500000 / divisor)`, divisor big-endian. |
| **HIGH** | That a part whose `declared_bars` is shorter than its segment plays once and then goes quiet, rather than looping to fill the segment. |
| **HIGH** | That a second, complete 384-slot container immediately following the primary one (see [Second Container](#second-container-4-variation-styles)) is how 4-variation styles represent their extra two variations, rather than a new on-disk layout. |
| **MEDIUM** | Arrangement codes 3 and 6 as "Variation2" / "Fill→Variation2". Where either carries data, that data is an exact duplicate of Variation / Fill→Variation — consistent with the names, but never observed holding genuinely distinct content within one container. |
| **MEDIUM** | That `b1 == 0x8A` is a real, named "Adaptive Chord Voicing" message type rather than filler. Its payload is undecoded, so it converts to no MIDI output; the reader records every occurrence verbatim rather than discarding it. |
| **LOW** | Which specific "VARIATION 1-4" number corresponds to a given (container, Basic/Advanced) pair; and whether Fill-type content populating the second container represents a genuine further fill variation. |
| **LOW** | The declared-length table's high byte; header fields 18/19; `b4` bits `0x40` and `0x08` (independent of the `0x80` continuation bit); the Program Change record's `b3` field; NRPN's target parameter. |

Treat any conversion built on this spec as a best-effort approximation, not
a guaranteed-faithful reproduction of the original performance data.

## ACV (`0x8A`) → SRA `GCV` (`CC 110`)

Because `.STL` ACV carries only binary presence/absence (`acv_count > 0`) rather than a hold-vs-retrigger flag, `stl.c` uses the compile-time macro `STL_SUSTAIN_TRANSITION_MODE` when emitting `CC 110` (GCV):

| `acv_count` | `CC 110` (GCV) | Engine Behavior |
|---|---|---|
| `0` | `0` | Non-sustained |
| `> 0` (default) | `127` (`MIDI_CC_SRA_GCV_ON`) | Sustained, **retrigger on chord change** |
| `> 0` (optional) | `64` (`MIDI_CC_SRA_GCV_HOLD`) | Sustained, **hold common actual pitches** |

## Reference Implementation

- `libsracore/stl.h` / `libsracore/stl.c` — the C99 reader and converter to
  `smf_t` / `.mid`.
- `libsracore/smf.h` / `libsracore/smf.c` — the standalone SMF 1.0 reader/writer
  this format is converted to.

## Acknowledgements

This format description would not exist without the following. The author
thanks them.

- **Peter's analysis of the `.STL` format**, published at
  <https://peterjazz.com/blognew/2018/03/11/ak47m-project-part-4/>.
- **`stl_analyser.py`**, contributed by **karri** in the thread
  <https://www.keyboardforums.com/threads/can-you-use-roland-styles-on-pc.31080/page-2>.
- **`RP-001_v1-0_Standard_MIDI_Files_Specification_96-1-4.pdf`** — the MMA
  "Standard MIDI Files 1.0" specification, which the converted output is
  written to.
