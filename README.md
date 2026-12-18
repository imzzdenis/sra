# Software-based Real-time Arranger — Version 4.34

**12-18-2026 · ZZ-Denis @ NazoMusic**

---

## Copyright Notice

All source code in this project is licensed under the **AGPLv3**
(GNU Affero General Public License, Version 3).

---

## System Requirements

1. Windows or Linux operating system
2. A MIDI IN/OUT device
3. A MIDI keyboard or MIDI controller

---

## Overview

1. **Full 18-section style playback & control.** Supports all four variations each of **Intro**, **Main**, **Fill-In**, and **Ending** (`A/B/C/D`), plus **Break**, with automatic section fallback and external command control.
2. **Headless / unattended operation.** Supports automatic startup via `sra.ini` (Linux) / `srawin.ini` (Windows), including true terminal-free background execution on Linux.
3. **Dedicated MIDI CTRL input & `ctrl.cfg` mapping.** Supports an optional second MIDI input device (`MIDI CTRL`) dedicated solely to triggering SRA commands without emitting notes, configurable via `ctrl.cfg`.
4. Provides real-time intelligent auto-accompaniment (simulates a live arranger keyboard).
5. Splits the keyboard into two zones: **Lower Channel** and **Upper Channel**.
6. **Plays commercial style files directly** — **Roland `.STL`** and **Yamaha
   `.STY` / `.PRS`** — no conversion step and no intermediate file. Style files
   can also be user-created as **SMF (MIDI Format 0)**, in either of SRA's two
   layouts: **format A** is the original `styleN.mid` design, whose five
   parameters (tempo, beat, IL, ML, EL) ride on Note On velocities and whose
   sustained-tone parts are fixed to Acc3/Acc4 (retrigger) and Acc5/Acc6
   (hold common pitches); **format B** is self-describing —
   an explicit header carries the real BPM, the time signature's denominator and
   all 18 section lengths, and each part declares for itself whether it is a
   sustained tone. *(SMF Format 1 is not supported.)*
7. **Turns a style into a song.** `stl2mid` / `sty2mid --sra 2` lay a `.STL` or
   `.STY` out as a continuous demo — every chord type and every section, end to
   end — so you can audition a style in any player or DAW. The very same file is
   a ready-to-play format B style: auditioning and installing are one step.
8. Fully controlled via the MIDI keyboard; no computer keyboard required.
9. \* The file `sra_init.hex` in the SRA directory can store MIDI messages for device initialization at startup.

---

## Setup Parameters

| Key | Parameter | Description |
|-----|-----------|-------------|
| `[W][X]` | MIDI Channel | The channel your keyboard transmits on |
| `[O]` | CTRL Offset | Shifts the command key zone. Values: `{-2, -1, 0, +1, +2}` — use `+1` for 88-key, `+2` to keep the full keyboard playable without command keys; for <61 keys, use `-1` (49-key) or `-2` (37-key) |
| `[R][V]` | Split Key | Left/right-hand keyboard split MIDI note (`1..127`, default `60` = C4). Notes strictly below this key drive left-hand chords; notes at or above it play right-hand melody |
| `[T][B]` | MIDI CTRL | Select optional second MIDI input device dedicated to control commands (saved as `midi_ctrl` in `sra.ini` / `srawin.ini`) |

---

## MIDI Keyboard Command Reference

> **C4 = Middle C**

| Key Combination | Function |
|-----------------|----------|
| `C7` | **Shift** (same role as the Shift key on a computer keyboard) |
| `B6` | Fill to Original |
| `A6` | Fill to Variation |
| `Bb6` | Start |
| `Ab6` | Intro / Ending *(press twice during Main/Fill playback to queue Intro; press again to toggle back to Ending)* |
| `Shift + F#6` | Fade Out |
| `Shift + Eb6` | Tempo + |
| `Shift + C#6` | Tempo − |
| `Shift + G6` | Change Mode |
| `Shift + F6` | Toggle M.Bass |
| `Shift + E6` | Toggle Acc. |
| `Shift + D6` | Toggle Acc.Bass |
| `Shift + C6` | Toggle Drum |
| `Shift + B6` | To Original |
| `Shift + A6` | To Variation |
| `Shift + Bb6` | Sync Start |
| `Shift + Ab6` | **Function** (see below) |

### Function Mode (`Shift + Ab6`)

Press `Shift + Ab6` while the rhythm is **stopped** to enter Function mode.
In this mode, each key loads a different style file (except Shift, Tempo+, Tempo−, Intro/Ending, Fade Out, and Start).

| Example | Action |
|---------|--------|
| `Shift+Ab6` + `C2` | Load `style36.mid` |
| `Shift+Ab6` + `C#2` | Load `style37.mid` |
| *(and so on…)* | |
| `Shift+Ab6` + Intro/Ending | Toggle MIDI Clock (Start/Stop) output / Reset |
| `Shift+Ab6` + Start | Octave shift (Upper keyboard) |
| `Shift+Ab6` + Fade Out | Octave shift (Lower keyboard) |
| `Shift+Ab6` + Tempo+ | Transpose + |
| `Shift+Ab6` + Tempo− | Transpose − |
| `Shift+Ab6` + Shift | Toggle On Bass (On/Off) |

---

## New in 4.34

* Updated `libsracore` to **1.18**:
  * Fixed `.STY`/`.PRS` Format B conversion in `sty.c` and `smf.c`: wrote `"SRA"` metadata at `tick = 0` before Setup events and flattened Setup event timestamps to `tick = 0` under `--sra 1/2`, and aligned trailing `SMF_META_END_OF_TRACK` (`max_eot_tick` preserved in `smf_to_format0()`) when the final section ends with a silent bar.
  * Relaxed Format B loading in `sracore_style.c`: `Fill A`/`Fill B` accept `> 1` bars (runtime playback plays bar 0 and returns to Main at the bar boundary), and missing Group 1 base slots (`Intro A`, `Main A`, `Fill A`, `Ending A == 0`) are synthesized as a silent 1-bar placeholder while keeping `B/C/D` fallback chains unchanged.
* Clarified `Error(3)` and `Error(5)` descriptions in documentation.

## New in 4.33

* Updated `libsracore` to **1.17**:
  * Extended `sra_select_intro_ending()` so pressing the same `Intro/Ending A..D` command twice while playing Main or Fill-In queues **Intro** (`ief = 2`, with `INTRO_CHAIN` fallback) at the next bar boundary instead of Ending (`ief = 1`); pressing the same key again toggles back to Ending.

## New in 4.32

* Updated `libsracore` to **1.16**:
  * Fixed `sra_dump_sty()` chord-kind stream desync when `chord_k` changes shortly before the next `chord_grids` boundary by tracking `active_chord_k` across `sra_count_note()`, `sra_dump_sty()`, `SRA_CMD_START`, bar boundaries, and style loading.

## New in 4.31

* Updated `libsracore` to **1.15**:
  * Enabled `STY_FILTER_MEGAVOICE_NOISE` by default (`1`) in `sty.c` so MegaVoice (`Bank MSB == 8`) high trigger notes (`>= 84`) are filtered out during `.STY`/`.PRS` playback and conversion (set to `0` to keep all notes verbatim).
* Updated `doc/LIBSRACORE.md` and `doc/LIBSRACORE_C.md` with `SraStatus.on_bass`, `SRA_CMD_TOGGLE_ON_BASS` (38 commands total), and playback-time `SRA_CMD_SYNC_START` behavior.

## New in 4.30

* Updated `libsracore` to **1.14**:
  * Added chord-change retrigger velocity scaling (`SRA_BEAT_STRENGTH_2/3/4/6`, `sra_beat_strength_pct()`, `SRA_RETRIGGER_ACC_PCT` / `SRA_RETRIGGER_ACCBASS_PCT`, and minimum velocity floors) in `sra_count_note()`.
  * Unified `.STY` non-C `source_root` parts to C root (`0`) templates in `sty_filter_note()`.
  * Added `CC 111` (NTR) and `CC 112` (High Key) support across `sty2mid` (`--sra 1/2` bar heads and `--gcv` `HKey` column) and real-time engine transposition (`transpose_acc_note()` / `transpose_bass_note()`, filtered from MIDI OUT).
  * Pressing `SRA_CMD_SYNC_START` during playback now clears the active chord and cuts sustaining ACC/ACCBASS notes while keeping drums and section playback running.
  * Added On Bass On/Off toggle (`SRA_CMD_TOGGLE_ON_BASS`, `SraStatus.on_bass`, `sra_refresh_on_bass()`); `Shift+Ab6 + Shift` in keyboard Function mode now toggles On Bass.
  * Added compile-time switch `SRA_STYLE_LOAD_BACKUP` (default `1`; `0` skips backup allocation and clears/stops on load failure).
  * Added external chord detection hook (`on_chord_detect` callback, `sracore_set_chord()`, public `ChordTypeId`).
  * Added compile-time switch `STY_FILTER_MEGAVOICE_NOISE` (default `1`; `1` filters MegaVoice `Bank MSB == 8` high trigger notes `>= 84`, `0` keeps all notes verbatim).

## New in 4.26

* Updated `libsracore` to **1.13**:
  * Allowed Format B `Fill B` (`slot 4`) to be `0` (absent), falling back automatically to `Fill A` (`slot 2`).
  * Added configurable left/right-hand split key (`sracore_set_split_point()` / `sracore_get_split_point()`, `1..127`, default `60`).
* **Configurable Split Key & UI key reassignment:**
  * Added `[R][V] Split Key` (`1..127`, default `60`) to the Linux and Windows setup screens (persisted as `split_point` in `sra.ini` / `srawin.ini`), and reassigned `MIDI CTRL` device selection from `[R][V]` to `[T][B]`.

## New in 4.25

* Updated `libsracore` to **1.12**:
  * Added compile-time switch `SRA1_MAIN_LCM` (default `1`) in `smf.h` to decouple cross-Main LCM alignment: `1` retains cross-Main A/B/C/D global LCM alignment, while `0` preserves each Main section's own bar length (`.STL` still aligns the 3 chords within each Main; `.STY` uses each Main's own bar count).
  * Added engine support for differing Main lengths (`Main A != Main B`) and missing `Main B` (`Main B == 0`, falling back to `Main A` across commands and Format B loading), with safe `ml` update and `session_time` reset when switching between `Original` and `Variation`.

## New in 4.24

- **Preserve full `Intro`/`Ending` playback when reserving `Main A–D`
  (`libsracore` 1.11).** Pressing `Main A–D` during `Intro` or `Ending` now
  keeps `pending_main_slot` queued until `Intro` finishes into `Main` (or
  `Ending` finishes cleanly) without cutting `Intro`/`Ending` short.
- **Buffered next-bar switching between different `Ending` sections
  (`libsracore` 1.11).** Pressing a different `Ending` while an `Ending` is
  playing now buffers via `pending_ending_slot` instead of overwriting
  `session_map[5]` mid-bar, switching cleanly at the next bar boundary.

---

## New in 4.23

- **Clean Note Off on hot-swap style load (`libsracore` 1.10).** When loading
  a new style while playback is active (`sracore_load_style()` /
  `sracore_load_style_memory()`), `sra_load_smf_buffer()` now preserves the
  previous active voice table before parsing and emits Note Off for every
  sounding note of the previous style, preventing stuck notes.
- **Next-bar switching between different `Ending` sections (`libsracore`
  1.10).** Pressing a different `Ending` while an `Ending` is already playing
  (e.g. `Ending C` during `Ending D`) now switches at the next bar boundary
  (even on the final bar), while re-pressing the same `Ending` is ignored so
  it finishes cleanly without restarting.

---

## New in 4.22

- **Mute un-CASM'd accompaniment tracks in `.STY`/`.PRS` `Main`/`Fill` sections
  (`sty2mid` / `.STY`, `libsracore` 1.9).** Per the Yamaha `CASM` spec,
  non-drum accompaniment channels in `Main`/`Fill` with no `Ctab`/`Ctb2` entry
  are now muted instead of playing untransposed raw notes (`Intro`/`Ending`
  and drum channels remain unchanged).
- **Enhanced `sty2mid --gcv` & `stl2mid --gcv` diagnostics.** `sty2mid --gcv`
  now prints `(SFF1)`/`(SFF2)` in the header, replaces `HiKey`/`NoteLo`/`NoteHi`
  with `Root`/`Chord`/`Mute (Mm7)` for chord-mismatch debugging, and reports
  raw note counts on CASM-absent rows; both `--gcv` footnotes now reflect full
  18-section loading.

---

## New in 4.21

- **Three-state GCV (`CC 110`) with common-tone hold on chord changes
  (`libsracore` 1.9).** `CC 110` now supports `0..42` (non-sustained),
  `43..84` (**hold matching actual MIDI pitches** without cutting them off),
  and `85..127` (**retrigger** all sustained notes).
- **Yamaha `.STY`/`.PRS` `RTR` → 3-state GCV mapping (`sty2mid` / `.STY`).**
  CASM `RTR` `0x01`/`0x02` (`Pitch shift`) now emit `CC 110 = 64` (hold),
  `0x03`/`0x04` (`Retrigger`) emit `CC 110 = 127` (retrigger), and `0x00`
  (`Stop`) emits `0`, with updated `sty2mid --gcv` reporting.
- **Format A `Acc5`/`Acc6` sustained-tone hold & `stl2mid` transition macro.**
  In Format A, `Acc3`/`Acc4` remain retrigger while `Acc5`/`Acc6` are now
  sustained with common-pitch hold; `stl.c` adds `STL_SUSTAIN_TRANSITION_MODE`
  (default retrigger `127`, configurable to hold `64`) and updates `stl2mid --gcv`.
- **Fix premature playback stop at `0xFF` end-of-buffer sentinel (`libsracore` 1.9).**
  `sra_dump_sty()` and `sra_count_note()` no longer trigger Stop when hitting the
  `0xFF` sentinel in a final segment shorter than `t_time` (such as 7th-chord
  `Break`), allowing `sra_step()` to finish the bar and transition back to `Main`.

---

## New in 4.20

- **Full 18-section switching, Break & format-agnostic fallback.** Added full
  `Intro A–D`, `Main A–D`, `Fill-In A–D`, and `Break` commands with unified
  `session_bars > 0` fallback (`MainC→MainA`, `MainD→MainB`, `FillC→FillA`,
  `FillD→FillB`, `Intro/Ending D→C→B→A`) and `SRA_CMD_TOGGLE_FILL_SWITCH`.
- **Dedicated `MIDI CTRL` second input device.** Added `[R/V] MIDI CTRL`
  (optional, default `none`), `sracore_midi_ctrl_in()`, and separate
  `CTRL_SRA_CMD_*` rules in `ctrl.cfg` (see `config/` presets).
- **INI startup & true Linux headless mode.** Added `sra.ini` / `srawin.ini`
  auto-start with `[F] SAVE & START`, 2-second interruptible countdown in
  interactive mode, and terminal-free background execution (`Ctrl+C` /
  `SIGTERM` exit) on Linux.
- **`libsracore` 1.8 API enhancements.** Decoupled `sracore_init()` from
  `style0.*` loading (two-step init + load), added `sracore_get_status()`
  snapshot API, 16-channel `CC #123` All Notes Off in `sra_reset()`, and
  beat-1 `on_beat` / `SRA_CMD_QUIT` seamless handoff protection (see
  `doc/LIBSRACORE.md` / `doc/LIBSRACORE_C.md`).
- **Expanded `CTRL Offset` range (`-2..+2`) & Windows layout fix.** Supports
  37/49/61/88-key layouts and `AdjustWindowRectEx` sizing on Windows.

---

## New in 4.13

- **Resolution-scaled chord detection.** Chord scanning now scales with the
  style's tick resolution (`clock_div`, e.g. 5 ticks at 120 PPQN / 20 ticks at
  480 PPQN) rather than a fixed 5-tick interval.
- **Beat-grid quantized accompaniment chord changes.** Chord name updates
  immediately on detection, while accompaniment re-voicing aligns to
  note-value-based beat subdivisions (`SRA_CHORD_GRID_DIVISOR`, default `2`),
  preventing stray triggers from staggered chord fingers. Sync Start remains
  immediate when stopped.

---

## New in 4.12

- **Full 18-section format B loading & fallback.** All 18 sections of format B
  styles are loaded; if any slot in sections 7–12 (`IntroB`, `MainC`, `FillInC`,
  `MainD`, `FillInD`, `EndingB`) has length 0, it automatically falls back to
  the corresponding slot in sections 1–6 (`IntroA`–`EndingA`) before
  validation.
- **Time signature & live beat display.** The frontend now shows **Chord, Time
  Signature, Tempo, and Current Beat** (`@..`, `.@.`, `..@`, etc., cleared when
  stopped). `libsracore` adds `on_time_sig`, `on_beat`, `sracore_beats_per_bar()`,
  `sracore_note_value()`, `sracore_current_beat()`, and `sracore_beat_str()`.
- **External command API & `ctrl.cfg` MIDI-IN control.** Added
  `sracore_command()`, `sracore_command_by_name()`, `sracore_load_style()`,
  `sracore_set_tempo()`, and `ctrl.cfg` (`MIDIIN_SRA_CMD_*`) to bind external
  MIDI IN NoteOn/NoteOff/CC events (including value-matched CC and `SET_TEMPO`
  via CC×2) to engine commands without emitting the trigger note.
- **Two-step init & in-memory style loading.** `sracore_init()` now initializes
  engine state without requiring `style0.*` on disk; callers then load a
  style via `sracore_load_style()` or `sracore_load_style_memory()` (`.mid`,
  `.stl`, or `.sty`/`.prs` streams directly from memory).
- **MIDI output deduplication & GCV filtering.** Filters redundant Program
  Change, Pitch Bend, Control Change, and Note Off messages, and strips
  internal GCV CC (`CC 110`) before sending to the MIDI OUT device.

---

## Fixed in 4.11

- **Section changes clear sustained notes.** Moving between Intro, Main, Fill-In
  and Ending no longer leaves the previous section's sustained parts ringing
  underneath the new one.
- **No stray long note when a chord is re-triggered.** Re-pressing the same
  chord repeatedly could leave a note sounding that belonged to a different
  section of the style.
- **Styles containing a long rest load correctly.** A rest of 6144 ticks or more
  is written as a two-byte delta time whose first byte could be mistaken for a
  controller message, which made the loader fail on those styles.

---

## New in 4.10

- **The engine loads `.STL` and `.STY` / `.PRS` style files directly.** Drop a
  `styleN.stl` or `styleN.sty` next to the executable and it plays; the file is
  converted **in memory** on load, with no intermediate file written.
- **Two converter tools ship alongside SRA:** `stl2mid` and `sty2mid`. Their
  `--sra 2` stage writes a *song-ified* MIDI file you can audition in any player
  or DAW — and that very same file **is** a playable SRA **format B** style, so
  auditioning and installing are the same step.
- **Per-channel sustained-tone control in format B.** Which accompaniment parts
  behave as sustained tones (e.g. Strings) now comes from the style itself
  rather than being fixed to Acc3/Acc4. See *SRA Format B* below.
- **Wider parameter ranges:** up to 18 beats per bar and up to 24 bars per
  section, in both formats.

---

## Style Sources and Load Order

SRA looks up a style by number and takes the **first file that exists**:

| Order | File | What it is |
|-------|------|------------|
| 1 | `styleN.mid` | A Standard MIDI File — format A or format B, detected automatically |
| 2 | `styleN.stl` | A **Roland** `.STL` style file |
| 3 | `styleN.sty` / `styleN.prs` | A `.STY` / `.PRS` style file |

Extensions are matched in both lower and upper case (`.MID`, `.STL`, `.STY`, `.PRS`).
Place style files in the **same directory** as the SRA executable
(e.g. `C:\NazoMusic-SRA\`). Files are named `style0` through `style127`; each
number is mapped to a key and loaded via Function mode.

A `.mid` file is tested for **format B first** (a strong signature — see below),
then for format A.

---

## Converter Tools: `stl2mid` and `sty2mid`

```
stl2mid [--sra [stage]] [--gcv] <input.STL>        <output.mid>
sty2mid [--sra [stage]] [--gcv] <input.sty|.prs>   <output.mid>
```

`--sra 2` is the stage you want:

```
stl2mid --sra 2 "MyStyle.STL" style36.mid
sty2mid --sra 2 "MyStyle.prs" style37.mid
```

The result is a single MIDI Format 0 file that plays back as a continuous
demo — every chord type and every section laid out end to end — so you can
listen to a style before committing to it. Because it also carries SRA's own
header, **the same file is immediately usable as a format B style**: just name
it `styleN.mid` and put it beside the executable.

(`--sra 1` writes the multi-track intermediate with section markers, useful for
inspecting a style in a DAW. Both tools accept upper- and lower-case extensions.)

### `--gcv`: a GCV report beside the .mid

`--gcv` writes a plain-text report next to the converted file — the `.mid` is
still produced as usual. The report's name comes from the output name with
`.mid` replaced by `.gcv.txt`:

```
stl2mid --sra 2 --gcv "MyStyle.STL" style36.mid     ->  style36.mid + style36.gcv.txt
sty2mid --sra 2 --gcv "MyStyle.prs" style37.mid     ->  style37.mid + style37.gcv.txt
```

It lists, for each of the six accompaniment parts Acc1–Acc6 and each section of
the style, the **complete raw source value** that GCV is derived from — not just
the on/off answer the converter consumes:

- `.STL`: every ACV record's full six bytes plus its tick (the converter only
  asks whether the track has any ACV record at all)
- `.STY`: the whole CASM Ctab/Ctb2 mid-range entry — RTR, NTR, NTT, High Key,
  Note Low/High Limit (the converter only reads RTR)

Useful when you want to know *why* a part is or isn't treated as a sustained
tone, or to check whether a source attribute carries more information than the
converter currently uses.

---

## SRA Format A — the original `styleN.mid` layout

### Parameters

Each format A style file contains five parameters placed in order in the first bar:

| Parameter | Range | Description |
|-----------|-------|-------------|
| `Tempo` | 10–125 | Initial tempo — enter **half** the actual BPM value |
| `Beat` | 1–18 | Beats per bar |
| `IL` | 1–24 | Number of bars in the intro section |
| `ML` \* | 1–24 | Number of bars in the main (normal) section |
| `EL` | 1–24 | Number of bars in the ending section |

> Refer to `style0.mid` using a DAW or MIDI editor for the exact format.
> Format A has no time-signature denominator; it is always treated as x/4.

### Section Order (from bar 2 onwards)

```
Chord C  : Intro → Original×ML → Original-to-Variation fill
         → Variation×ML → Variation-to-Original fill → Ending →
Chord Cm : Intro → Original×ML → Original-to-Variation fill
         → Variation×ML → Variation-to-Original fill → Ending →
Chord C7 : Intro → Original×ML → Original-to-Variation fill
         → Variation×ML → Variation-to-Original fill → Ending
```

- Each style bar must begin with initialization commands (e.g. MIDI PATCH / BANK settings).
- **Acc3–Acc6 are the sustained-tone parts** (e.g. Strings / Pads): their
  notes are carried across the bar line and re-voiced to the new chord —
  **Acc3/Acc4** retrigger all notes on chord change, while **Acc5/Acc6**
  hold matching actual pitches without cutting them off. This is fixed in
  format A — the layout has no way to say otherwise.

---

## SRA Format B — produced by `stl2mid` / `sty2mid --sra 2`

Format B is self-describing: a Sequencer-Specific meta event at tick 0 carries
the tempo in **real BPM** (not halved), the beat note value (the x/**y** of the
time signature, which format A cannot express), the beats per bar, and the
length of each of 18 style sections. Nothing has to be inferred from note
velocities, and the signature is strong enough that detection is unambiguous.

The 18 sections are three groups of six. The engine plays **group 2**
(IntroB, MainC, FillInC, MainD, FillInD, EndingB), which is the group the
converters fill with the style's Advanced/variation material.

### Sustained tones follow the style, not the channel number

Format B carries a per-channel **GCV** (General Chord Voicing) marker. A channel
whose GCV is **on** is treated as sustained tones; a channel whose GCV is **off**
is not. `stl2mid` derives this from the source `.STL` track's ACV data,
`sty2mid` from the CASM Retrigger Rule — so the arranger follows what the style
author actually declared instead of assuming the sustained parts sit on Acc3–Acc6.

Only the six accompaniment parts Acc1–Acc6 take part; a GCV marker on
Acc.Bass, Drum or SubDrum is ignored, since those have their own voicing rules.

---

## MIDI Channel Assignments

These apply to both formats. A style file may use only these channels.

| Channel | Name | Role |
|---------|------|------|
| Ch2 | Acc.Bass | Auto bass |
| Ch5 | Acc1 | Accompaniment part 1 |
| Ch6 | Acc2 | Accompaniment part 2 |
| Ch7 | Acc3 | Accompaniment part 3 (format A sustained: retrigger) |
| Ch8 | Acc4 | Accompaniment part 4 (format A sustained: retrigger) |
| Ch9 | SubDrum | Secondary percussion |
| Ch10 | Drum | Drum kit |
| Ch12 | Acc5 | Accompaniment part 5 (format A sustained: hold common pitches) |
| Ch13 | Acc6 | Accompaniment part 6 (format A sustained: hold common pitches) |

---

## FAQ

**1. After installation, how do I select a style?**

After installation you will have one style file: `style0.mid`, which loads automatically when SRA starts. To begin on a 61-key keyboard, press the highest Bb (`Bb7`) to start the rhythm.

For **Sync Start**, hold the highest C (`C8`) — keep it held — then press `Bb7` and release. The rhythm will start as soon as you play a chord.

Chords are detected using a three-key method and support chord inversions (C, C/G, C/D, etc.). The current chord and tempo are shown on screen.

To change styles, download or create additional style files. Name them `style36.mid`, `style37.mid`, etc. To load `style36.mid`, hold Shift (`C8`), press `Ab7`, then release. The system enters style-selection mode. On a 61-key keyboard, `C3` (the lowest key) maps to number 36, so pressing `C3` loads `style36.mid`. `D3` loads `style38.mid`, and so on.

**2. After selecting a style, how do I adjust the tempo?**

Hold Shift (`C8`) and press `C#7` to increase tempo, or `Eb7` to decrease it. Each press changes the tempo by 1.

---

## Error Codes

| Code | Description |
|------|-------------|
| `Error(1)` | Style file not found |
| `Error(2)` | Style file format invalid |
| `Error(3)` | Style file parameters out of range |
| `Error(4)` | Style file contains an invalid MIDI channel |
| `Error(5)` | Style file bar is missing initialization data or exceeds bar length |
| `Error(6)` | Style file has insufficient bars |
| `Error(7)` | Style file data exceeds buffer size |
| `Error(888)` | MIDI input device error |
| `Error(999)` | MIDI output device error |

---

## Project Scope & Direction

- The **libsracore** API and control architecture are now mature and well-defined (see `doc/LIBSRACORE.md` and `doc/LIBSRACORE_C.md`). With its platform-independent design and compact footprint, the core engine also has strong potential for porting to embedded systems (such as ESP32-S3 with 2MB/4MB PSRAM). You are welcome to **fork** this project to build a GUI or port it to other platforms.
- Development focus will remain on the **libsracore** core engine rather than desktop UI frameworks (such as Qt, SDL, or JACK). If you wish to build or customize a UI or frontend, please **fork** this project.
- Community contributions of `ctrl.cfg` presets for different MIDI keyboards and controllers are warmly welcomed (see the blank template at `build/config/_blank.cfg`) so users can share and reuse ready-made mappings.

---

Compatible soundfonts for SRA: https://archive.org/details/SF_zzdenis
