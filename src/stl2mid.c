/*
 * stl2mid.c - CLI: read a Roland-style .STL file, convert it to a .mid file.
 *
 *   stl2mid [--sra [stage]] [--gcv] <input.STL> <output.mid>
 *
 * The input's name is never inspected: the file is identified by its
 * content, so any extension in any case (.STL, .stl, .Stl, or none at
 * all) is accepted.
 *
 * See stl.h for the format write-up and the confidence levels of what's
 * decoded vs. still-heuristic. Prints a short summary of what it found
 * (style name, per-track program/channel/note-count) so the conversion
 * can be sanity-checked without needing a MIDI player.
 *
 * --sra selects stl_to_smf_sra()/stl_to_smf_sra1() instead of
 * stl_to_smf(): the "SRA 節奏格式" skeleton, keeping
 * the full Major/minor/seventh chord loop throughout (.STL genuinely has
 * 3 distinct chords, unlike .STY), for side-by-side comparison with
 * sty2mid --sra. [stage] is optional and defaults to 2 (see below); 0 is
 * labeling-only (stl_to_smf_sra()'s output is identical to
 * stl_to_smf()'s); stage 1 additionally fills blank measures and expands
 * Main A/B/C/D to a single LCM folded across all three chords, rejecting
 * files that don't meet its preconditions (stl_to_smf_sra1() - see
 * stl.h); stage 2 takes stage 1's own output completely unchanged and
 * merges it from SMF format 1 (one track per part) into format 0 (one
 * track, every part's events interleaved by tick - see
 * smf_to_format0() in smf.h) - it has no conversion logic of its own,
 * so any future change to stage 1's own logic automatically carries
 * through to stage 2's output too. Any other stage number is rejected
 * rather than guessed at.
 */
#include "smf.h"
#include "stl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Derives the --gcv report's path from the .mid output path: a trailing
   ".mid" (any case) is replaced by ".gcv.txt", otherwise ".gcv.txt" is
   appended.  Returns 0 on success, -1 if the result would not fit. */
static int gcv_report_path(const char *mid, char *out, size_t cap) {
    size_t n = strlen(mid);
    if (n >= 4) {
        const char *e = mid + n - 4;
        if ((e[0] == '.') &&
            (e[1] == 'm' || e[1] == 'M') &&
            (e[2] == 'i' || e[2] == 'I') &&
            (e[3] == 'd' || e[3] == 'D')) n -= 4;
    }
    if (n + sizeof(".gcv.txt") > cap) return -1;
    memcpy(out, mid, n);
    memcpy(out + n, ".gcv.txt", sizeof(".gcv.txt"));
    return 0;
}

static void print_tracks(const stl_track_t *tracks, uint32_t track_count) {
    uint32_t i;
    for (i = 0; i < track_count; i++) {
        const stl_track_t *t = &tracks[i];
        int program = -1;
        unsigned n_cc = 0, n_pb = 0;
        uint32_t k;

        for (k = 0; k < t->ctrl_count; k++) {
            switch (t->ctrl_events[k].kind) {
                case STL_CTRL_PROGRAM_CHANGE:
                    if (program < 0) program = t->ctrl_events[k].data1;
                    break;
                case STL_CTRL_CONTROL_CHANGE: n_cc++; break;
                case STL_CTRL_PITCH_BEND:     n_pb++; break;
            }
        }

        printf("  [%2u] @%-7u len=%-6u bars=%-3d %-6s %-16s%-9s (%-5s) program=%-3d notes=%-5u ccs=%-4u pbends=%u acvs=%u\n",
               (unsigned)i, (unsigned)t->file_offset, (unsigned)t->length, t->declared_bars,
               stl_part_name(t->part), stl_arrangement_name(t->arrangement),
               t->advanced ? " Advanced" : "", stl_chord_name(t->chord),
               program, (unsigned)t->note_count, n_cc, n_pb, (unsigned)t->acv_count);
    }
}

int main(int argc, char **argv) {
    stl_status_t stl_st;
    smf_status_t smf_st;
    stl_file_t *stl;
    smf_t *smf;
    int use_sra = 0, want_gcv = 0;
    long sra_stage = 2; /* default when --sra is given with no explicit stage - see this file's header comment */
    int argi = 1;

    while (argc > argi && strcmp(argv[argi], "--gcv") == 0) { want_gcv = 1; argi++; }
    if (argc > argi && strcmp(argv[argi], "--sra") == 0) {
        use_sra = 1;
        argi++;
        if (argc > argi) {
            char *end;
            long stage = strtol(argv[argi], &end, 10);
            if (*end == '\0' && end != argv[argi]) {
                if (stage != 0 && stage != 1 && stage != 2) {
                    fprintf(stderr, "error: unsupported --sra stage %ld (only 0, 1, and 2 are defined)\n", stage);
                    return 2;
                }
                sra_stage = stage;
                argi++;
            }
        }
    }
    while (argc > argi && strcmp(argv[argi], "--gcv") == 0) { want_gcv = 1; argi++; }
    if (argc - argi != 2) {
        fprintf(stderr, "usage: %s [--sra [stage]] [--gcv] <input.STL> <output.mid>\n", argv[0]);
        return 2;
    }

    stl = stl_load_file(argv[argi], &stl_st);
    if (!stl) {
        fprintf(stderr, "error reading %s: %s\n", argv[argi], stl_strerror(stl_st));
        return 1;
    }

    printf("style name       : \"%s\"\n", stl->name);
    printf("header fields    : [18]=%u [19]=%u (raw, see stl.h)\n",
           (unsigned)stl->header_field_18, (unsigned)stl->header_field_19);
    printf("tempo            : %d BPM (divisor 0x%04x)\n",
           stl_tempo_bpm(stl->tempo_divisor), (unsigned)stl->tempo_divisor);
    printf("time signature   : %u/%u\n", (unsigned)stl->time_sig_num[0],
           1u << stl->time_sig_den_pow2[0]);
    printf("unique tracks    : %u (out of %u address-table slots)\n",
           (unsigned)stl->track_count, (unsigned)STL_NUM_SLOTS);
    print_tracks(stl->tracks, stl->track_count);
    if (stl->has_variation2) {
        printf("second container : %u unique tracks (see stl.h: a 4-variation style's\n"
               "                   other 2 variations, spread across this container's\n"
               "                   own Basic/Advanced axis - see SPEC_STL.md)\n",
               (unsigned)stl->track_count2);
        print_tracks(stl->tracks2, stl->track_count2);
    }

    if (use_sra && (sra_stage == 1 || sra_stage == 2)) {
        smf = stl_to_smf_sra1(stl, &stl_st);
        if (!smf) {
            fprintf(stderr, "error converting to SMF: %s\n", stl_strerror(stl_st));
            stl_free(stl);
            return 1;
        }
        if (sra_stage == 2) {
            /* Stage 2 has no conversion logic of its own - see this
               file's header comment - it just reformats stage 1's own
               output, unchanged, from format 1 to format 0. */
            smf_t *merged = smf_to_format0(smf, &smf_st);
            smf_free(smf);
            if (!merged) {
                fprintf(stderr, "error merging to SMF format 0: %s\n", smf_strerror(smf_st));
                stl_free(stl);
                return 1;
            }
            smf = merged;
        }
    } else {
        smf = use_sra ? stl_to_smf_sra(stl, &smf_st) : stl_to_smf(stl, &smf_st);
        if (!smf) {
            fprintf(stderr, "error converting to SMF: %s\n", smf_strerror(smf_st));
            stl_free(stl);
            return 1;
        }
    }

    smf_st = smf_save_file(smf, argv[argi + 1]);
    smf_free(smf);
    if (smf_st != SMF_OK) {
        fprintf(stderr, "error writing %s: %s\n", argv[argi + 1], smf_strerror(smf_st));
        stl_free(stl);
        return 1;
    }

    printf("wrote %s\n", argv[argi + 1]);

    if (want_gcv) {
        char rpath[1024];
        if (gcv_report_path(argv[argi + 1], rpath, sizeof(rpath)) != 0) {
            fprintf(stderr, "error: --gcv report path too long\n");
            stl_free(stl);
            return 1;
        }
        stl_st = stl_write_gcv_report(stl, argv[argi], argv[argi + 1], rpath);
        if (stl_st != STL_OK) {
            fprintf(stderr, "error writing %s: %s\n", rpath, stl_strerror(stl_st));
            stl_free(stl);
            return 1;
        }
        printf("wrote %s\n", rpath);
    }
    /* Freed only here: --gcv's report is written from the parsed
       stl_file_t AFTER the .mid, so the conversion no longer owns the
       right to release it. */
    stl_free(stl);
    return 0;
}
