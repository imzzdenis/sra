/*
 * sty2mid.c - CLI: read a Yamaha-style .sty/.prs file, convert it to a
 * .mid file.
 *
 *   sty2mid [--sra [stage]] [--gcv] <input.sty|.prs> <output.mid>
 *
 * The input's name is never inspected: the file is identified by its
 * content, so any extension in any case (.sty, .STY, .prs, .PRS, or
 * none at all) is accepted.
 *
 * See sty.h for the format write-up and the explicit scope decisions
 * (no live chord transposition, no section repetition). Prints a short
 * summary of what it found (style name, which style parts are present,
 * per-channel event counts) so the conversion can be sanity-checked
 * without needing a MIDI player.
 *
 * --sra selects sty_to_smf_sra()/sty_to_smf_sra1() instead of
 * sty_to_smf(): the same style parts, re-ordered to line up with the
 * .STL "SRA 節奏格式" container-expansion shape for
 * side-by-side comparison with stl2mid --sra. This is an experimental/
 * exploratory layout, not a more correct conversion. [stage] is
 * optional and defaults to 2 (see below); 0 is single-chord reordering
 * only (sty_to_smf_sra()); stage 1 additionally copies that whole
 * walkthrough three times - labeled " (Major)"/" (minor)"/" (7th)", to
 * match .STL's native x3-chord shape, not a claim that .STY really has
 * 3 chord variants - and expands Main A/B/C/D to their LCM within each
 * chord copy (sty_to_smf_sra1() - see sty.h); stage 2 takes stage 1's
 * own output completely unchanged and merges it from SMF format 1 (one
 * track per channel) into format 0 (one track, every channel's events
 * interleaved by tick - see smf_to_format0() in smf.h) - it has no
 * conversion logic of its own, so any future change to stage 1's own
 * logic automatically carries through to stage 2's output too. Any
 * other stage number is rejected rather than guessed at.
 */
#include "smf.h"
#include "sty.h"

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

int main(int argc, char **argv) {
    sty_status_t sty_st;
    smf_status_t smf_st;
    sty_file_t *sty;
    smf_t *smf;
    int i;
    int use_sra = 0;
    long sra_stage = 2; /* default when --sra is given with no explicit stage - see this file's header comment */
    int want_gcv = 0;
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
        fprintf(stderr, "usage: %s [--sra [stage]] [--gcv] <input.sty|.prs> <output.mid>\n", argv[0]);
        return 2;
    }

    sty = sty_load_file(argv[argi], &sty_st);
    if (!sty) {
        fprintf(stderr, "error reading %s: %s\n", argv[argi], sty_strerror(sty_st));
        return 1;
    }

    printf("style name    : \"%s\" (%s)\n", sty->style_name, sty->is_sff2 ? "SFF2" : "SFF1");
    printf("setup length  : %u ticks\n", (unsigned)sty->setup_end_tick);
    printf("tempo         : %s\n", sty->has_tempo ? "present" : "absent");
    printf("time sig      : %s\n", sty->has_timesig ? "present" : "absent");

    printf("style parts   :\n");
    for (i = 0; i < STY_SEC_COUNT; i++) {
        const sty_section_range_t *r = &sty->sections[i];
        if (!r->present) continue;
        printf("  %-12s @%-7u len=%u ticks\n", sty_section_name((sty_section_t)i),
               (unsigned)r->start_tick, (unsigned)(r->end_tick - r->start_tick));
    }

    printf("channel labels:\n");
    for (i = 0; i < 16; i++) {
        const char *name = sty->channel_label[i].name[0] ? sty->channel_label[i].name
                                                           : sty_channel_default_name(i);
        if (name[0]) printf("  ch%-2d : %s\n", i + 1, name);
    }

    if (!use_sra) {
        smf = sty_to_smf(sty, &smf_st);
    } else if (sra_stage == 1 || sra_stage == 2) {
        smf = sty_to_smf_sra1(sty, &smf_st);
    } else {
        smf = sty_to_smf_sra(sty, &smf_st);
    }
    if (!smf) {
        fprintf(stderr, "error converting to SMF: %s\n", smf_strerror(smf_st));
        sty_free(sty);
        return 1;
    }
    if (use_sra && sra_stage == 2) {
        /* Stage 2 has no conversion logic of its own - see this file's
           header comment - it just reformats stage 1's own output,
           unchanged, from format 1 to format 0. */
        smf_t *merged = smf_to_format0(smf, &smf_st);
        smf_free(smf);
        if (!merged) {
            fprintf(stderr, "error merging to SMF format 0: %s\n", smf_strerror(smf_st));
            sty_free(sty);
            return 1;
        }
        smf = merged;
    }

    smf_st = smf_save_file(smf, argv[argi + 1]);
    smf_free(smf);
    if (smf_st != SMF_OK) {
        fprintf(stderr, "error writing %s: %s\n", argv[argi + 1], smf_strerror(smf_st));
        sty_free(sty);
        return 1;
    }

    printf("wrote %s\n", argv[argi + 1]);

    if (want_gcv) {
        char rpath[1024];
        if (gcv_report_path(argv[argi + 1], rpath, sizeof(rpath)) != 0) {
            fprintf(stderr, "error: --gcv report path too long\n");
            sty_free(sty);
            return 1;
        }
        sty_st = sty_write_gcv_report(sty, argv[argi], argv[argi + 1], rpath);
        if (sty_st != STY_OK) {
            fprintf(stderr, "error writing %s: %s\n", rpath, sty_strerror(sty_st));
            sty_free(sty);
            return 1;
        }
        printf("wrote %s\n", rpath);
    }
    /* Freed only here: --gcv's report is written from the parsed
       sty_file_t AFTER the .mid, so the conversion no longer owns the
       right to release it. */
    sty_free(sty);
    return 0;
}
