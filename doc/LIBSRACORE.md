# `libsracore` Public API Reference

`libsracore` is the platform-independent real-time arranger core engine for SRA (Software-based Real-time Arranger). All internal state is hidden behind the opaque `SraCore *` handle defined in `src/libsracore/sracore.h`.

---

## 1. Quick Start & Lifecycle

Initializing an engine instance and loading a style is a **two-step** process (`sracore_init()` does not require `style0.*` on disk):

```c
#include "sracore.h"

SraCore *sra = sracore_create();
sracore_set_callbacks(sra, &cb);      /* on_error & on_timer are required */
sracore_set_channel(sra, 0, 0);       /* MIDI ch 0..15, ctrl offset in semitones */

if (sracore_init(sra) == 0) {         /* pure instance init (loads optional ctrl.cfg) */
    /* Step 2: load from disk OR from memory */
    if (sracore_load_style(sra, 0) /* or sracore_load_style_memory(sra, buf, len, SRA_SRC_AUTO) */) {
        sracore_command(sra, SRA_CMD_START);
    }
}

/* Real-time loop (under host mutex) */
sracore_step(sra);
while (sracore_drain_output(sra, msg) > 0) {
    /* send 1..3 MIDI bytes */
}

sracore_destroy(sra);
```

### Threading & Locking Rules
- `libsracore` contains **no internal mutex**.
- **Must share one critical section / mutex**: `sracore_step()`, `sracore_midi_in()`, `sracore_midi_ctrl_in()`, `sracore_drain_output()`, `sracore_command()`, `sracore_set_tempo()`, `sracore_command_by_name()`, `sracore_load_style()`, `sracore_load_style_memory()`, and `sracore_is_ahead()`.
- **Safe to call from UI / other threads**: `sracore_chord_name()`, `sracore_tempo()`, `sracore_beats_per_bar()`, `sracore_note_value()`, `sracore_current_beat()`, `sracore_beat_str()`, `sracore_last_error()`, `sracore_should_quit()`. For `sracore_get_status()`, calling under the same mutex guarantees a completely atomic snapshot.

---

## 2. Lifecycle & Setup Functions

| Function | Description |
|---|---|
| `SraCore *sracore_create(void)` | Allocate and zero-initialize a new `SraCore` instance. Returns `NULL` on out-of-memory. |
| `void sracore_destroy(SraCore *sra)` | Free all resources owned by `sra`, including the style buffer and rollback snapshot. |
| `void sracore_set_channel(SraCore *sra, int channel, int offset)` | Set main keyboard MIDI channel (`0..15`, typically `0` or `3`) and control-note semitone offset (`12 * ctrl_offset`). Call before `sracore_init()`. |
| `void sracore_set_split_point(SraCore *sra, int note)` | Set left/right-hand keyboard split note (clamped to `1..127`, default `60` = C4). Notes strictly below `note` drive chord detection; notes at or above `note` pass through as right-hand melody. Safe to call before or after `sracore_init()`. |
| `int sracore_get_split_point(const SraCore *sra)` | Return the current split note (`1..127`, default `60`). |
| `void sracore_set_callbacks(SraCore *sra, const SraCallbacks *cb)` | Install callback pointers and `userdata`. Call before `sracore_init()`. |
| `int sracore_init(SraCore *sra)` | Allocate internal buffers, load optional `ctrl.cfg`, set default timing (`120 BPM`, `4/4`), reset MIDI state (`sra_reset(sra, 0)`), and seed clock via `on_timer`. Does **not** load any style. Returns `0` on success, `1` on out-of-memory. |

---

## 3. Callbacks (`SraCallbacks`)

```c
typedef struct {
    SraChordCb   on_chord;     /* may be NULL */
    SraTempoCb   on_tempo;     /* may be NULL */
    SraTimeSigCb on_time_sig;  /* may be NULL */
    SraBeatCb    on_beat;      /* may be NULL */
    SraErrorCb   on_error;     /* must not be NULL */
    SraTimerCb   on_timer;     /* must not be NULL */
    SraQuitCb        on_quit;         /* may be NULL */
    SraChordDetectCb on_chord_detect; /* may be NULL */
    void            *userdata;
} SraCallbacks;
```

| Callback | Signature | When Called & Notes |
|---|---|---|
| `on_timer` | `void (*)(SraCore *sra, void *userdata)` | **Required.** Called from `sracore_init()` and `sracore_step()`. Must call `sracore_set_now_usec(sra, usec)` with monotonic microseconds before returning. |
| `on_error` | `void (*)(SraCore *sra, int code, void *userdata)` | **Required.** Called on allocation or style-load error (codes `1..7`). Style-load errors are recoverable and roll back to the previous style. |
| `on_chord` | `void (*)(SraCore *sra, void *userdata)` | Called whenever the detected chord name changes (including clearing to `""` when stopped or chord released). |
| `on_tempo` | `void (*)(SraCore *sra, void *userdata)` | Called when tempo changes (e.g., style load, `TEMPO_UP/DOWN`, `SET_TEMPO`). |
| `on_time_sig` | `void (*)(SraCore *sra, void *userdata)` | Called when a style loads and sets `beats_per_bar` / `note_value`. |
| `on_beat` | `void (*)(SraCore *sra, void *userdata)` | Called when `current_beat` changes (`1..beats_per_bar`) during playback, or resets to `0` on stop. Note: at bar beat 1, `on_beat` fires **before** any notes of the new bar are emitted; if `on_beat` stops or quits the engine, no notes of that bar are generated (enables seamless dual-instance handoff). |
| `on_quit` | `void (*)(SraCore *sra, void *userdata)` | Called when `SRA_CMD_QUIT` requests shutdown. Before `on_quit` runs, the engine already stops playback / sends All Notes Off into the output queue; the host should flush `sracore_drain_output()` before exiting. |
| `on_chord_detect` | `int (*)(SraCore *sra, const SRABYTE *notes, int count, void *userdata)` | Optional custom chord recognizer hook. `notes` contains `count` held chord-zone MIDI note numbers sorted ascending. Call `sracore_set_chord()` inside and return non-zero to override the built-in recognizer, or return `0` to fall back to the built-in recognizer. |

---

## 4. Real-Time Engine, Clock & MIDI I/O

| Function | Description |
|---|---|
| `void sracore_step(SraCore *sra)` | Advance the arranger by one time slice (calls `on_timer`, processes timing, transitions, and chord voicing). |
| `void sracore_set_now_usec(SraCore *sra, long usec)` | Set current monotonic clock in microseconds (called inside `on_timer`). |
| `long sracore_get_now_usec(const SraCore *sra)` | Return last timestamp set by `sracore_set_now_usec()`. |
| `int sracore_is_ahead(const SraCore *sra)` | Non-zero when no tick is due yet; the engine thread may yield (e.g., sleep 1 ms). |
| `void sracore_midi_in(SraCore *sra, SRABYTE raw_status, SRABYTE data1, SRABYTE data2)` | Feed a decoded MIDI message from the main keyboard. Checks `ctrl.cfg` `MIDIIN_SRA_CMD_*` rules first; unmatched notes pass through to chord detection / melody output on `key_ch`. |
| `int sracore_midi_ctrl_in(SraCore *sra, SRABYTE raw_status, SRABYTE data1, SRABYTE data2)` | Feed a decoded MIDI message from a dedicated MIDI CTRL device. Only checks `ctrl.cfg` `CTRL_SRA_CMD_*` rules (preserving raw channel); **never** emits notes or audio events. Returns `1` if a command matched and executed, `0` otherwise. |
| `int sracore_drain_output(SraCore *sra, SRABYTE buf[3])` | Pop the next MIDI message (`1..3` bytes) from the output queue. Returns byte count, or `0` if empty. Filters internal GCV/NTR/HighKey (`CC 110..112`) and deduplicates redundant PC/PB/CC/NoteOff (never drops `CC 120` or `CC 123`). |
| `void sracore_set_chord(SraCore *sra, int root, int bass, ChordTypeId type)` | Apply a recognized chord (typically called from `on_chord_detect`): `root` is `0..11` (`C..B`), `bass` is `0..11` (or `< 0` to pick automatically from lowest held key / `root` according to `on_bass`), and `type` is `ChordTypeId` (`0..CHORD_COUNT-1`). |

---

## 5. Style Loading (`sracore_load_style*`)

Supports `.mid` (SRA Format A & Format B), Roland `.stl`, and Yamaha `.sty` / `.prs`.

| Function | Description |
|---|---|
| `int sracore_load_style(SraCore *sra, int style_num)` | Load `style<N>.mid/.stl/.sty/.prs` (`N = 0..127`) from the current working directory. Returns `1` on success, `0` on failure (calls `on_error` and rolls back). |
| `int sracore_load_style_memory(SraCore *sra, const void *data, size_t len, SraStyleSource src_type)` | Load style from an in-memory byte stream (`data != NULL`, `len > 0`). Caller keeps ownership of `data` and may free it after return. Returns `1` on success, `0` on failure (calls `on_error` and rolls back). |

### `SraStyleSource`
- `SRA_SRC_AUTO` — Auto-detect `.mid` (Format A/B), `.stl`, or `.sty`/`.prs`
- `SRA_SRC_MID` — Standard MIDI File (SRA Format A/B)
- `SRA_SRC_STL` — Roland `.STL`
- `SRA_SRC_STY` — Yamaha `.STY` / `.PRS`

### Style-Load Error Codes
| Code | Meaning |
|---|---|
| `1` | File not found, unreadable, empty buffer, or out of memory |
| `2` | Invalid style format / conversion failure |
| `3` | Style parameter out of range (tempo / beat / IL / ML / EL) |
| `4` | Style uses an invalid MIDI channel |
| `5` | Style measure data incomplete |
| `6` | Style measure count does not match IL / ML / EL |
| `7` | Style data exceeds internal buffer (`STYLESIZE`) |

---

## 6. State & Status Queries

### Individual Display Getters
- `const char *sracore_chord_name(const SraCore *sra)` — Current chord string (e.g., `"Cm7"`, `""`).
- `SRABYTE sracore_tempo(const SraCore *sra)` — Current tempo in BPM (`20..250`).
- `SRABYTE sracore_beats_per_bar(const SraCore *sra)` — Time signature numerator (`1..18`).
- `SRABYTE sracore_note_value(const SraCore *sra)` — Time signature denominator (`2, 4, 8, 16`).
- `int sracore_current_beat(const SraCore *sra)` — Current beat (`1..beats_per_bar`), or `0` when stopped.
- `const char *sracore_beat_str(const SraCore *sra)` — Beat indicator string (e.g., `"@.."`, `".@."`, or `""`).
- `int sracore_last_error(const SraCore *sra)` / `void sracore_clear_error(SraCore *sra)` — Read/clear last error code.
- `int sracore_should_quit(const SraCore *sra)` — Non-zero once shutdown was requested.

### Unified Snapshot (`sracore_get_status`)
```c
int sracore_get_status(const SraCore *sra, SraStatus *out);
```
Fills `out` with an atomic copy of all engine parameters (`1` on success, `0` if `sra` or `out` is `NULL`):

| Group | Fields |
|---|---|
| **Style & Metadata** | `style_loaded`, `style_name[16]`, `tempo`, `beats_per_bar`, `note_value`, `section_bars[18]` (`0` = section absent) |
| **Playback & Progress** | `playing`, `sync_start`, `fadeout`, `fill_pending`, `ie_pending`, `active_slot` (`0..17` or `-1`), `pending_main_slot` (`-1` if none), `current_bar` (1-based, `0` stopped), `total_bars`, `current_beat`, `beat_str[20]` |
| **Chord** | `chord_name[12]`, `chord_active` |
| **Part & Feature Toggles** | `part_mbass`, `part_acc`, `part_acc_bass`, `part_drum`, `midi_clock`, `fill_switch`, `chord_mode`, `func_mode`, `on_bass` |
| **Pitch / Patch / Channel** | `key_channel` (`0..15`), `transpose` (`-6..+6`), `octave_offset` (`-12/0/+12`), `lower_octave_offset` (`-12/0/+12`), `melody_patch` (`0..127`) |
| **Error / Quit** | `last_error`, `should_quit` |

---

## 7. Command API & `SraCommand` (`SRA_CMD_*`)

### Command Functions
- `int sracore_command(SraCore *sra, SraCommand cmd)` — Execute command by enum ID. Returns `1` if valid and executed (`SRA_CMD_START` returns `0` if `!style_loaded` when starting).
- `int sracore_set_tempo(SraCore *sra, int bpm)` — Set tempo directly (clamped to `20..250` BPM).
- `int sracore_command_by_name(SraCore *sra, const char *name)` — Case-insensitive command by name (e.g., `"START"`, `"FILL_C"`, `"LOAD_STYLE 12"`, `"SET_TEMPO 128"`).
- `const char *sracore_command_name(SraCommand cmd)` — Return canonical command name, or `NULL` if out of range.

### Complete `SraCommand` Reference (38 Commands)
Section/Fill/Break commands are format-agnostic and automatically fall back based on `section_bars[slot] > 0`:

| Enum | Name | Description |
|---|---|---|
| `SRA_CMD_START` | `START` | Toggle Start / Stop playback (returns `0` when stopped if no style is loaded). |
| `SRA_CMD_STOP` | `STOP` | Stop playback if currently playing. |
| `SRA_CMD_SYNC_START` | `SYNC_START` | While stopped: arm Sync Start (starts playback on next chord input). While playing: clear active chord and silence ACC/ACCBASS while drums keep playing. |
| `SRA_CMD_INTRO_ENDING_A` | `INTRO_ENDING_A` | Queue Intro A (while stopped) or Ending A (while playing). |
| `SRA_CMD_INTRO_ENDING_B` | `INTRO_ENDING_B` | Queue Intro B / Ending B (falls back `B -> A` if absent). |
| `SRA_CMD_INTRO_ENDING_C` | `INTRO_ENDING_C` | Queue Intro C / Ending C (falls back `C -> B -> A` if absent). |
| `SRA_CMD_INTRO_ENDING_D` | `INTRO_ENDING_D` | Queue Intro D / Ending D (falls back `D -> C -> B -> A` if absent). |
| `SRA_CMD_BREAK` | `BREAK` | Trigger Break (slot 17); falls back to current Fill-In if Break is absent. |
| `SRA_CMD_FILL_A` | `FILL_A` | Trigger Fill-In A; if `fill_switch` is on, transitions to Main B. |
| `SRA_CMD_FILL_B` | `FILL_B` | Trigger Fill-In B; if `fill_switch` is on, transitions to Main C (or Main A if absent). |
| `SRA_CMD_FILL_C` | `FILL_C` | Trigger Fill-In C (falls back to A); if `fill_switch` is on, transitions to Main D (falls back to B). |
| `SRA_CMD_FILL_D` | `FILL_D` | Trigger Fill-In D (falls back to B); if `fill_switch` is on, transitions to Main C (falls back to A). |
| `SRA_CMD_MAIN_A` | `MAIN_A` | Switch to Main A at next bar boundary without fill. |
| `SRA_CMD_MAIN_B` | `MAIN_B` | Switch to Main B at next bar boundary without fill. |
| `SRA_CMD_MAIN_C` | `MAIN_C` | Switch to Main C (falls back to Main A if absent). |
| `SRA_CMD_MAIN_D` | `MAIN_D` | Switch to Main D (falls back to Main B if absent). |
| `SRA_CMD_FADEOUT` | `FADEOUT` | Toggle Fade Out. |
| `SRA_CMD_TEMPO_UP` | `TEMPO_UP` | Increase tempo by 1 BPM (max 250). |
| `SRA_CMD_TEMPO_DOWN` | `TEMPO_DOWN` | Decrease tempo by 1 BPM (min 20). |
| `SRA_CMD_CHORD_MODE` | `CHORD_MODE` | Toggle chord detection mode. |
| `SRA_CMD_TOGGLE_MBASS` | `TOGGLE_MBASS` | Toggle Manual Bass part. |
| `SRA_CMD_TOGGLE_ACC` | `TOGGLE_ACC` | Toggle Accompaniment parts. |
| `SRA_CMD_TOGGLE_ACCBASS` | `TOGGLE_ACCBASS` | Toggle Auto Bass part. |
| `SRA_CMD_TOGGLE_DRUM` | `TOGGLE_DRUM` | Toggle Drum / SubDrum parts. |
| `SRA_CMD_TOGGLE_CLOCK` | `TOGGLE_CLOCK` | Toggle MIDI Clock (`0xF8`/`0xFA`/`0xFC`) output. |
| `SRA_CMD_TOGGLE_FILL_SWITCH` | `TOGGLE_FILL_SWITCH` | Toggle whether Fill-In advances to the target Main section (default: on). |
| `SRA_CMD_RESET` | `RESET` | Send MIDI reset (`CC #123` All Notes Off on all 16 channels, Pitch Wheel center on accompaniment, CC7/CC11/CC91, default `LOWER`/`MBASS` patches, optional `sra_init.hex`). |
| `SRA_CMD_OCTAVE_SHIFT` | `OCTAVE_SHIFT` | Cycle keyboard octave offset (`-12 / 0 / +12`). |
| `SRA_CMD_LOWER_OCTAVE_SHIFT` | `LOWER_OCTAVE_SHIFT` | Cycle Lower octave offset (`-12 / 0 / +12`). |
| `SRA_CMD_TRANSPOSE_UP` | `TRANSPOSE_UP` | Transpose +1 semitone (max +6). |
| `SRA_CMD_TRANSPOSE_DOWN` | `TRANSPOSE_DOWN` | Transpose -1 semitone (min -6). |
| `SRA_CMD_PATCH_UP` | `PATCH_UP` | Upper melody patch +1 (max 127). |
| `SRA_CMD_PATCH_DOWN` | `PATCH_DOWN` | Upper melody patch -1 (min 0). |
| `SRA_CMD_SET_TEMPO` | `SET_TEMPO` | Set tempo (`20..250` BPM; via `sracore_set_tempo()` or `CC * 2` in `ctrl.cfg`). |
| `SRA_CMD_FUNC_MODE_ON` | `FUNC_MODE_ON` | Enter Function mode. |
| `SRA_CMD_FUNC_MODE_OFF` | `FUNC_MODE_OFF` | Exit Function mode. |
| `SRA_CMD_QUIT` | `QUIT` | Stop/All-Notes-Off and trigger `on_quit` / `sracore_should_quit()`. |
| `SRA_CMD_TOGGLE_ON_BASS` | `TOGGLE_ON_BASS` | Toggle On Bass (slash-chord / lowest-key bass inversion) on/off; also matches alias `"ON_BASS"`. |
| `SRA_CMD_COUNT` | — | Sentinel enum value (`38`), representing total command count (not executable). |

---

## 8. `ctrl.cfg` MIDI Mapping Format

`sracore_init()` loads `ctrl.cfg` from the current working directory if present (missing file is not an error):
- `MIDIIN_SRA_CMD_<NAME>=Ch<1..16> <NoteOn|NoteOff|CC> <0..127> [0..127]` — matched by `sracore_midi_in()`
- `CTRL_SRA_CMD_<NAME>=Ch<1..16> <NoteOn|NoteOff|CC> <0..127> [0..127]` — matched by `sracore_midi_ctrl_in()`
- For `CC`, omitting the 4th number matches any CC value (`0..127`); for `SET_TEMPO`, `BPM = data2 * 2`.
