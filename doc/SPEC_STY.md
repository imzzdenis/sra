# Yamaha `.STY`/`.PRS` Style File Format — Reference

Reference for this library's understanding of the Yamaha "Style File"
format (`.sty`, and its `.prs` Pro Style variant, which uses the identical
container).

This document covers the areas the library implements directly —
principally file structure, Tempo and Time Signature handling. It is not a
complete transcription of the format; `sty.h`'s file header comment
describes the fuller picture of what `sty.c` implements (CASM channel
labeling/remapping, section-ordering scope, per-section setup replay).

## File Structure

A style file is a standard SMF format-0 file (the "MIDI section" — MThd
plus exactly one MTrk, ordinary delta-time / running-status / meta-event
encoding), followed by zero or more self-describing extension chunks shaped
like a generic SMF "alien chunk" (4-byte ASCII id, 4-byte big-endian
length, that many data bytes):

| Chunk | Contents |
|---|---|
| `CASM` | Channel-to-part mapping, mute and transposition rules |
| `OTSc` | One Touch Setting presets |
| `FNRc` | Music Finder database |
| `MHhd` | Rare; purpose undocumented |

Because these all share the ordinary SMF alien-chunk shape, a generic SMF
loader parses the MIDI section correctly and silently skips the rest, as
the SMF specification requires.

Inside the MIDI section, every style part's musical content (Intro A, Main
A, Fill In AA, Ending A, …) lives in that one shared MIDI track. A Marker
meta-event whose text is the part's name (e.g. `"Main A"`) marks where that
part's data begins; the part runs up to the next marker of any kind.

The very first measure instead carries setup markers: `"SFF1"` / `"SFF2"`
(format version) followed by the style name as a Track Name meta-event,
then `"SInt"` followed by the Program Change / Control Change / SysEx
events that establish each channel's default instrument, volume, pan,
reverb and chorus before any style part plays.

The eight accompaniment parts — Sub Rhythm, Rhythm, Bass, Chord 1, Chord 2,
Pad, Phrase 1, Phrase 2 — are fixed MIDI channels 9–16 within that track.

## Tempo

**The Set Tempo meta-event (`0xFF 0x51`) is not a once-per-file constant.**
A style file commonly carries many of them, but only the first one — inside
the setup block, before any section marker — states the style's nominal
tempo.

The later ones are real tempo curves, not redundant restatements:

| Section type | Set Tempo usage |
|---|---|
| Setup block | Exactly one, the style's nominal tempo |
| Ending | Commonly carries a ritardando curve (a descending ramp of several events) |
| Intro | Occasionally carries a curve of its own |
| Main, Fill In | Never carries one |

Some files also restate the setup value verbatim at a section boundary;
such a restatement carries no musical change.

**This converter's behaviour**: `sty_to_smf()` captures and emits only the
setup-block Set Tempo value, at tick 0 of the output, and ignores every
later one. Section-specific tempo curves are deliberately not reproduced,
matching `stl_to_smf()`'s single fixed tempo for the whole file.

## Time Signature

**Unlike Tempo, Time Signature is a once-per-file constant.** A style file
carries exactly one Time Signature meta-event (`0xFF 0x58`), in the setup
block, and it applies uniformly to every section. `sty_to_smf()` copies
that one event verbatim to tick 0 of the output.

## CASM `RTR` → SRA `GCV` (`CC 110`)

In `CASM` (`Ctab` / `Ctb2` `range_mid`), the Retrigger Rule (`RTR`) defines how sustained notes behave on chord changes:

| `RTR` | Meaning | `CC 110` (GCV) | Engine Behavior |
|---|---|---|---|
| `0x00` | Stop | `0` | Non-sustained (not retriggered) |
| `0x01` | Pitch shift | `64` | Sustained, **hold common actual pitches** |
| `0x02` | Pitch shift to root | `64` | Sustained, **hold common actual pitches** |
| `0x03` | Retrigger | `127` | Sustained, **retrigger on chord change** |
| `0x04` | Retrigger to root | `127` | Sustained, **retrigger on chord change** |

## Reference Implementation

- `libsracore/sty.h` / `libsracore/sty.c` — the C99 reader and converter.
- `libsracore/smf.h` / `libsracore/smf.c` — the standalone SMF 1.0 reader/writer
  the MIDI section is parsed with.

## Acknowledgements

This format description would not exist without the following. The author
thanks them.

- **"Style Files — Introduction and Details" v2.1**
  (`StyleFileDescription_v21.pdf`), by **Peter Wierzba** and
  **Michael P. Bedesem** — the community specification this format
  description is taken from.
- **`RP-001_v1-0_Standard_MIDI_Files_Specification_96-1-4.pdf`** — the MMA
  "Standard MIDI Files 1.0" specification, which the container and its
  MIDI section are built on.
