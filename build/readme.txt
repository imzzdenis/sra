==========================================================================
***Software-based Real-time Arranger Version 4.34***
............................12-18-2026 by ZZ-Denis @ NazoMusic
==========================================================================

Copyright Notice:
    All source code in this project is licensed under the AGPLv3
    (GNU Affero General Public License, Version 3).

System Requirements:
    (1) Windows or Linux operating system.
    (2) A MIDI IN/OUT device.
    (3) A MIDI keyboard or MIDI controller.

Overview:
    (1) Full 18-section style playback and control: supports all four
        variations each of Intro, Main, Fill-In, and Ending (A/B/C/D) plus
        Break, with automatic section fallback and external command control.
    (2) Headless / unattended operation: supports automatic startup via
        sra.ini (Linux) / srawin.ini (Windows), including true terminal-free
        background execution on Linux.
    (3) Dedicated MIDI CTRL input & ctrl.cfg mapping: supports an optional
        second MIDI input device (MIDI CTRL) dedicated solely to triggering
        SRA commands without emitting notes.
    (4) Provides real-time intelligent auto-accompaniment
        (simulates a live arranger keyboard).
    (5) Splits the keyboard into two zones: Lower Channel and Upper Channel.
    (6) PLAYS COMMERCIAL STYLE FILES DIRECTLY - Roland .STL and Yamaha
        .STY / .PRS - with no conversion step and no intermediate file.
        Style files can also be user-created as SMF (MIDI Format 0), in
        either of SRA's two layouts:
            format A  the original styleN.mid design. Its five parameters
                      (Tempo, Beat, IL, ML, EL) ride on Note On velocities,
                      and the sustained-tone parts are fixed to Acc3/Acc4
                      (retrigger) and Acc5/Acc6 (hold common pitches).
            format B  self-describing. An explicit header carries the real
                      BPM, the time signature's denominator and all 18
                      section lengths, and each part declares for itself
                      whether it is a sustained tone.
        (SMF Format 1 is not supported.)
    (7) TURNS A STYLE INTO A SONG - a feature of its own. stl2mid /
        sty2mid --sra 2 lay a .STL or .STY out as a continuous demo: every
        chord type and every section, end to end, so you can audition a
        style in any player or DAW. The very same file is a ready-to-play
        format B style, so auditioning and installing are one step.
    (8) Fully controlled via the MIDI keyboard; no computer keyboard required.
   *(9) The file sra_init.hex in the SRA directory can store MIDI messages
        for device initialization at startup.

SRA Setup Parameters:
[W][X] MIDI Channel:     The channel your keyboard transmits on.
[O] CTRL Offset:         Shifts the command key zone (see below). Values: {-2, -1, 0, +1, +2}
                         Use +1 for an 88-key keyboard, or +2 to keep the full
                         keyboard playable (no command keys).
                         For < 61 keys, use -1 (49-key) or -2 (37-key).
[R][V] Split Key:        Left/right-hand keyboard split MIDI note (1..127,
                         default 60 = C4; saved as split_point in INI).
[T][B] MIDI CTRL:        Select optional second MIDI input device for commands.

MIDI Keyboard Command Reference:
    **[C4 = Middle C]**

    C7  (Shift — same role as the Shift key on a computer keyboard)
    B6  (Fill to Original)
    A6  (Fill to Variation)
    Bb6 (Start)
    Ab6 (Intro / Ending; press twice during playback to queue Intro)
        Shift + F#6  (Fade Out)
        Shift + Eb6  (Tempo +)
        Shift + C#6  (Tempo -)
        Shift + G6   (Change Mode)
        Shift + F6   (Toggle M.Bass)
        Shift + E6   (Toggle Acc.)
        Shift + D6   (Toggle Acc.Bass)
        Shift + C6   (Toggle Drum)
    Shift + B6   (To Original)
    Shift + A6   (To Variation)
    Shift + Bb6  (Sync Start)
   *Shift + Ab6  (Function)

   □ The Shift+Ab6 (Function) mode:
        Press Shift+Ab6 while the rhythm is stopped to enter Function mode.
        In this mode, each key loads a different style file (except Shift,
        Tempo+, Tempo-, Intro/Ending, Fade Out, and Start).

        EX: Shift+Ab6 + C2             Load style36.mid
        EX: Shift+Ab6 + C#2            Load style37.mid
                                       .
                                       .
                                       .
                                       .
        EX: Shift+Ab6 + Intro/Ending   Toggle MIDI Clock (Start/Stop) output / Reset
        EX: Shift+Ab6 + Start          Octave shift (Upper keyboard)
        EX: Shift+Ab6 + Fade Out       Octave shift (Lower keyboard)
        EX: Shift+Ab6 + Tempo+         Transpose +
        EX: Shift+Ab6 + Tempo-         Transpose -
        EX: Shift+Ab6 + Shift          Toggle On Bass (On/Off)

New in Version 4.34:
* Updated libsracore to 1.18:
  - Fixed .STY/.PRS Format B conversion in sty.c and smf.c: placed "SRA" metadata at tick 0 before Setup events, flattened Setup timestamps to tick 0 under --sra 1/2, and preserved trailing SMF_META_END_OF_TRACK alignment (max_eot_tick in smf_to_format0()) for silent final bars.
  - Relaxed Format B loading in sracore_style.c: Fill A/B allow > 1 bars (runtime plays bar 0 and returns to Main), and missing Group 1 base slots (Intro A / Main A / Fill A / Ending A == 0) are synthesized as a silent 1-bar placeholder while keeping B/C/D fallbacks unchanged.
* Clarified Error(3) and Error(5) descriptions.

New in Version 4.33:
* Updated libsracore to 1.17:
  - Double-pressing the same Intro/Ending A..D key during Main or Fill-In playback queues Intro at the next bar boundary (pressing again toggles back to Ending).

New in Version 4.32:
* Updated libsracore to 1.16:
  - Fixed sra_dump_sty() chord-kind stream desync on mid-grid chord_k changes by tracking active_chord_k across sra_count_note(), sra_dump_sty(), SRA_CMD_START, bar boundaries, and style loading.

New in Version 4.31:
* Updated libsracore to 1.15:
  - Changed STY_FILTER_MEGAVOICE_NOISE default from 0 to 1 in sty.c so MegaVoice (Bank MSB == 8) high trigger notes (>= 84) are filtered by default.
* Updated doc/LIBSRACORE.md and doc/LIBSRACORE_C.md with SraStatus.on_bass, SRA_CMD_TOGGLE_ON_BASS (38 commands), and playback-time SRA_CMD_SYNC_START behavior.

New in Version 4.30:
* Updated libsracore to 1.14:
  - Added chord-change retrigger velocity scaling with beat strength tables and ACC/ACCBASS floor protection.
  - Unified .STY non-C source_root parts to C root (0) templates in sty_filter_note().
  - Added CC 111 (NTR) and CC 112 (High Key) support in sty2mid (--sra 1/2 and --gcv HKey) and real-time engine transposition (filtered from MIDI OUT).
  - Pressing SYNC during playback now clears the chord and silences ACC/ACCBASS while drums keep playing.
  - Added On Bass On/Off toggle (SRA_CMD_TOGGLE_ON_BASS; Shift+Ab6 + Shift in Function mode).
  - Added compile-time switches SRA_STYLE_LOAD_BACKUP (default 1) and STY_FILTER_MEGAVOICE_NOISE (default 1).
  - Added external chord detection hook (on_chord_detect callback, sracore_set_chord(), public ChordTypeId).

New in Version 4.26:
* Updated libsracore to 1.13:
  - Allowed Format B Fill B (slot 4) to be 0 (absent), falling back automatically to Fill A (slot 2).
  - Added configurable split key API (sracore_set_split_point() / sracore_get_split_point(), 1..127, default 60).
* Configurable Split Key & UI key reassignment:
  - Added [R][V] Split Key (1..127, default 60; saved as split_point in sra.ini/srawin.ini) to both Linux and Windows setup screens, and moved MIDI CTRL selection from [R][V] to [T][B].

New in Version 4.25:
* Updated libsracore to 1.12:
  - Added SRA1_MAIN_LCM compile-time switch (default 1) in smf.h to control cross-Main LCM alignment (1: global Main A/B/C/D LCM; 0: each Main keeps its own length).
  - Added engine support for differing Main lengths (Main A != Main B) and missing Main B (falling back to Main A), with safe measure length update and session_time reset when switching Original/Variation.

New in Version 4.24:
    (1) Preserve full Intro/Ending playback when reserving Main A-D
        (libsracore 1.11): pressing Main A-D during Intro or Ending queues the
        target Main without interrupting Intro/Ending, applying once Main begins.
    (2) Buffered next-bar switching between different Ending sections
        (libsracore 1.11): pressing another Ending during Ending playback now
        buffers until the next bar boundary instead of switching mid-bar.

New in Version 4.23:
    (1) Clean Note Off on hot-swap style load (libsracore 1.10): loading a
        new style while playing now preserves the previous active voice table
        and emits Note Off for all sounding notes, preventing stuck notes.
    (2) Next-bar switching between different Ending sections (libsracore 1.10):
        pressing a different Ending during an Ending switches at the next bar
        (even on the final bar), while re-pressing the same Ending is ignored.

New in Version 4.22:
    (1) Mute un-CASM'd accompaniment tracks in .STY/.PRS Main/Fill sections
        (sty2mid / .STY, libsracore 1.9): non-drum accompaniment channels in
        Main/Fill without a CASM Ctab/Ctb2 entry are muted instead of playing
        untransposed raw notes (Intro/Ending and drum tracks preserved).
    (2) Enhanced sty2mid --gcv & stl2mid --gcv reports: sty2mid --gcv now
        shows (SFF1)/(SFF2), replaces HiKey/NoteLo/NoteHi with Root/Chord/
        Mute (Mm7), and reports raw note counts on CASM-absent rows; both
        --gcv footnotes now reflect full 18-section loading.

New in Version 4.21:
    (1) Three-state GCV (CC 110) with common-tone hold on chord changes
        (libsracore 1.9): 0..42 non-sustained, 43..84 hold matching actual
        MIDI pitches without cutting off, 85..127 retrigger.
    (2) Yamaha .STY/.PRS RTR -> 3-state GCV mapping (sty2mid / .STY):
        RTR 0x01/0x02 (Pitch shift) -> Hold (64), 0x03/0x04 (Retrigger) ->
        Retrigger (127), 0x00 (Stop) -> Off (0), plus updated --gcv report.
    (3) Format A Acc5/Acc6 sustained-tone hold & stl2mid transition macro:
        in Format A, Acc3/Acc4 retrigger and Acc5/Acc6 hold common pitches;
        stl.c adds STL_SUSTAIN_TRANSITION_MODE (default 127) and --gcv update.
    (4) Fix premature stop on 0xFF end-of-buffer sentinel (libsracore 1.9):
        hitting 0xFF in a final segment shorter than one bar (such as 7th-chord
        Break) now finishes the bar and returns to Main instead of stopping.

New in Version 4.20:
    (1) Full 18-section switching, Break & format-agnostic fallback. Added full
        Intro A-D, Main A-D, Fill-In A-D, and Break commands with unified
        automatic fallback and SRA_CMD_TOGGLE_FILL_SWITCH.
    (2) Dedicated MIDI CTRL second input device. Added [R][V] MIDI CTRL
        (optional, default none), sracore_midi_ctrl_in(), and independent
        CTRL_SRA_CMD_* mappings in ctrl.cfg (see config/ presets).
    (3) INI startup & true Linux headless mode. Added sra.ini / srawin.ini
        auto-start with [F] SAVE & START, 2s interruptible countdown in
        interactive mode, and terminal-free background execution (Ctrl+C /
        SIGTERM exit) on Linux.
    (4) libsracore 1.8 API enhancements. Decoupled sracore_init() from
        style0.* loading, added sracore_get_status() snapshot API, 16-channel
        CC #123 All Notes Off in sra_reset(), and beat-1 on_beat /
        SRA_CMD_QUIT seamless handoff protection (see doc/LIBSRACORE.md).
    (5) Expanded CTRL Offset range (-2..+2) & Windows layout fix.

New in Version 4.13:
    (1) Resolution-scaled chord detection. Chord scanning now scales with the
        style's tick resolution (5 ticks at 120 PPQN / 20 ticks at 480 PPQN)
        instead of a fixed 5-tick interval.
    (2) Beat-grid quantized accompaniment chord changes. Chord display updates
        immediately, while accompaniment re-voicing aligns to beat subdivision
        grids (SRA_CHORD_GRID_DIVISOR, default 2) to absorb staggered finger
        timing. Sync Start remains immediate while stopped.

New in Version 4.12:
    (1) Full 18-section format B loading & fallback. All 18 sections are
        loaded; if any slot in sections 7-12 (IntroB, MainC, FillInC, MainD,
        FillInD, EndingB) has length 0, it is automatically filled from the
        corresponding slot in sections 1-6 (IntroA-EndingA) before validation.
    (2) Time signature & live beat display. The UI now displays Chord, Time
        Signature, Tempo, and Current Beat (@.., .@., ..@, etc.; cleared when
        stopped), backed by new libsracore callbacks and query APIs.
    (3) External command API & ctrl.cfg MIDI-IN control. Commands can now be
        triggered by enum/name or mapped in ctrl.cfg (MIDIIN_SRA_CMD_*) to
        incoming MIDI NoteOn, NoteOff, or CC events (including SET_TEMPO and
        FUNC_MODE_ON/OFF) without sounding the trigger note.
    (4) In-memory style loading. sracore_load_style_memory() loads .mid,
        .stl, or .sty/.prs byte streams directly from memory.
    (5) MIDI output deduplication & GCV filtering. Filters redundant Program
        Change, Pitch Bend, Control Change, and Note Off messages, and drops
        internal GCV CC (CC 110) before output to the MIDI OUT device.

Fixed in Version 4.11:
    (1) Section changes clear sustained notes. Moving between Intro, Main,
        Fill-In and Ending no longer leaves the previous section's sustained
        parts ringing underneath the new one.
    (2) No stray long note when a chord is re-triggered. Re-pressing the same
        chord repeatedly could leave a note sounding that belonged to a
        different section of the style.
    (3) Styles containing a long rest load correctly. A rest of 6144 ticks or
        more is written as a two-byte delta time whose first byte could be
        mistaken for a controller message, which made the loader fail on those
        styles.

New in Version 4.10:
    (1) The engine loads .STL and .STY / .PRS style files directly. Drop a
        styleN.stl or styleN.sty next to the executable and it plays; the file
        is converted in memory on load, with no intermediate file written.
    (2) Two converter tools ship alongside SRA: stl2mid and sty2mid. Their
        --sra 2 stage writes a "song-ified" MIDI file you can audition in any
        player or DAW - and that very same file IS a playable SRA format B
        style, so auditioning and installing are the same step.
    (3) Per-channel sustained-tone control in format B: which accompaniment
        parts behave as sustained tones (e.g. Strings) now comes from the style
        itself rather than being fixed to Acc3/Acc4.
    (4) Wider parameter ranges: up to 18 beats per bar and up to 24 bars per
        section, in both formats.

Style Sources and Load Order:
    SRA looks up a style by number and takes the first file that exists:
        1. styleN.mid               A Standard MIDI File - format A or format B,
                                    detected automatically.
        2. styleN.stl               A Roland .STL style file.
        3. styleN.sty / styleN.prs  A .STY / .PRS style file.

    Extensions are matched in both lower and upper case (.MID .STL .STY .PRS).
    Place style files in the same directory as the SRA executable.
    (e.g. C:\NazoMusic-SRA\)
    Files are named style0 through style127; each number is mapped to a key and
    loaded via the Function mode described above.

    A .mid file is tested for format B first (a strong signature - see below),
    then for format A.

Converter Tools - stl2mid and sty2mid:
    stl2mid [--sra [stage]] [--gcv] <input.STL>       <output.mid>
    sty2mid [--sra [stage]] [--gcv] <input.sty|.prs>  <output.mid>

    --sra 2 is the stage you want:
        stl2mid --sra 2 "MyStyle.STL" style36.mid
        sty2mid --sra 2 "MyStyle.prs" style37.mid

    The result is a single MIDI Format 0 file that plays back as a continuous
    demo - every chord type and every section laid out end to end - so you can
    listen to a style before committing to it. Because it also carries SRA's own
    header, the same file is immediately usable as a format B style: just name it
    styleN.mid and put it beside the executable.

    (--sra 1 writes the multi-track intermediate with section markers, useful for
    inspecting a style in a DAW. Both tools accept upper- and lower-case
    extensions.)

    --gcv writes a plain-text GCV report next to the converted file; the .mid is
    still produced as usual. The report's name is the output name with .mid
    replaced by .gcv.txt:

        stl2mid --sra 2 --gcv "MyStyle.STL" style36.mid
            -> style36.mid + style36.gcv.txt

    For each of the six accompaniment parts Acc1-Acc6 and each section of the
    style it lists the COMPLETE raw source value GCV is derived from, not just
    the on/off answer the converter consumes:
        .STL  every ACV record's full six bytes plus its tick (the converter
              only asks whether the track has any ACV record at all)
        .STY  the whole CASM Ctab/Ctb2 mid-range entry - RTR, NTR, NTT, High
              Key, Note Low/High Limit (the converter only reads RTR)

SRA Format A - the original styleN.mid layout:
    (1) Save in SMF Format 0. Files can be named style0.mid through style127.mid.
    (2) Parameter setup (refer to style0.mid as a reference):
        Each format A style file contains five parameters: Tempo, Beat, IL, ML, EL.
        Tempo: Initial tempo. Enter half the actual BPM value. (10 <= Tempo <= 125)
        Beat:  Beats per bar. EX: 4. (1 <= Beat <= 18)
        IL:    Number of bars in the intro section. (1 <= IL <= 24)
       *ML:    Number of bars in the main (normal) section. (1 <= ML <= 24)
        EL:    Number of bars in the ending section. (1 <= EL <= 24)
        [] Place the five parameters in order in the first bar of the MIDI file.
           Refer to style0.mid using a DAW or MIDI editor for the exact format.
           Format A has no time-signature denominator; it is always treated
           as x/4.
    (3) Starting from the second bar, sections must appear in the following order:
        Chord C  Intro -> Chord C  Original*ML -> Chord C  Original-to-Variation fill
            -> Chord C  Variation*ML -> Chord C  Variation-to-Original fill
            -> Chord C  Ending ->
        Chord Cm Intro -> Chord Cm Original*ML -> Chord Cm Original-to-Variation fill
            -> Chord Cm Variation*ML -> Chord Cm Variation-to-Original fill
            -> Chord Cm Ending ->
        Chord C7 Intro -> Chord C7 Original*ML -> Chord C7 Original-to-Variation fill
            -> Chord C7 Variation*ML -> Chord C7 Variation-to-Original fill
            -> Chord C7 Ending
    (4) Each style bar must begin with initialization commands
        (e.g. MIDI PATCH / BANK settings).
    (5) Acc3-Acc6 are the sustained-tone parts (e.g. Strings / Pads): their
        notes are carried across the bar line and re-voiced to the new chord -
        Acc3/Acc4 retrigger all notes on chord change, while Acc5/Acc6 hold
        matching actual pitches. This is fixed in format A - the layout has
        no way to say otherwise.

SRA Format B - produced by stl2mid / sty2mid --sra 2:
    Format B is self-describing: a Sequencer-Specific meta event at tick 0
    carries the tempo in real BPM (not halved), the beat note value (the x/y of
    the time signature, which format A cannot express), the beats per bar, and
    the length of each of 18 style sections. Nothing has to be inferred from
    note velocities, and the signature is strong enough that detection is
    unambiguous.

    The 18 sections are three groups of six. The engine plays group 2
    (IntroB, MainC, FillInC, MainD, FillInD, EndingB), which is the group the
    converters fill with the style's Advanced/variation material.

    Sustained tones follow the style, not the channel number:
        Format B carries a per-channel GCV (General Chord Voicing) marker. A
        channel whose GCV is on is treated as sustained tones; one whose GCV is
        off is not. stl2mid derives this from the source .STL track's ACV data,
        sty2mid from the CASM Retrigger Rule - so the arranger follows what the
        style author actually declared instead of assuming the sustained parts
        sit on Acc3-Acc6.
        Only the six accompaniment parts Acc1-Acc6 take part; a GCV marker on
        Acc.Bass, Drum or SubDrum is ignored, since those have their own
        voicing rules.

MIDI Channel Assignments (both formats):
    A style file may use only these channels.
        Ch2:  Acc.Bass  (auto bass)
        Ch5:  Acc1      (accompaniment part 1)
        Ch6:  Acc2      (accompaniment part 2)
        Ch7:  Acc3      (accompaniment part 3, format A sustained: retrigger)
        Ch8:  Acc4      (accompaniment part 4, format A sustained: retrigger)
        Ch9:  SubDrum   (secondary percussion)
        Ch10: Drum      (drum kit)
        Ch12: Acc5      (accompaniment part 5, format A sustained: hold common)
        Ch13: Acc6      (accompaniment part 6, format A sustained: hold common)

FAQ:

    1. After installation, how do I select a style?
           After installation you will have one style file: style0.mid, which
       loads automatically when SRA starts. To begin on a 61-key keyboard,
       press the highest Bb (Bb7) to start the rhythm. For Sync Start, hold
       the highest C (C8) — keep it held — then press Bb7 and release.
       The rhythm will start as soon as you play a chord. Chords are detected
       using a three-key method and support chord inversions (C, C/G, C/D, etc.).
       The current chord and tempo are shown on screen.
           To change styles, download or create additional style files. Name
       them style36.mid, style37.mid, etc. To load style36.mid, hold Shift (C8),
       press Ab7, then release. The system enters style-selection mode where each
       key maps to a style file. On a 61-key keyboard, C3 (the lowest key) maps
       to number 36, so pressing C3 loads style36.mid. D3 loads style38.mid,
       and so on.
    2. After selecting a style, how do I adjust the tempo?
           Hold Shift (C8) and press C#7 to increase tempo, or Eb7 to decrease
       it. Each press changes the tempo by 1.

Error Codes:
    Error(1)      Style file not found
    Error(2)      Style file format invalid
    Error(3)      Style file parameters out of range
    Error(4)      Style file contains an invalid MIDI channel
    Error(5)      Style file bar is missing initialization data or exceeds bar length
    Error(6)      Style file has insufficient bars
    Error(7)      Style file data exceeds buffer size
    Error(888)    MIDI input device error
    Error(999)    MIDI output device error

Project Scope & Direction:
* The libsracore API and control architecture are now mature and well-defined
  (see doc/LIBSRACORE.md and doc/LIBSRACORE_C.md). With its platform-independent
  design and compact footprint, the core engine also has strong potential for
  porting to embedded systems (such as ESP32-S3 with 2MB/4MB PSRAM). You are
  welcome to fork this project to build a GUI or port it to other platforms.
* Development focus remains on the libsracore core engine rather than desktop
  UI frameworks (such as Qt, SDL, or JACK). If you wish to build or customize
  a UI or frontend, please fork this project.
* Community contributions of ctrl.cfg presets for different MIDI keyboards and
  controllers are warmly welcomed (see the blank template at config/_blank.cfg)
  so users can share and reuse ready-made mappings.

* Compatible soundfonts for SRA: https://archive.org/details/SF_zzdenis
