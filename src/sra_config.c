/* sra_config.c — cross-platform INI startup configuration loader */

#include "sra_config.h"
#include <ctype.h>
#include <stdlib.h>

static char *ini_trim(char *s) {
    char *end;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return s;
    end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) end--;
    *end = '\0';
    return s;
}

static int ini_strieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int ini_stristr(const char *haystack, const char *needle) {
    size_t nlen;
    if (!haystack || !needle || !*needle) return 0;
    nlen = strlen(needle);
    for (; *haystack; haystack++) {
        size_t i = 0;
        while (i < nlen && haystack[i] &&
               tolower((unsigned char)haystack[i]) ==
               tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static int ini_parse_int(const char *s, int *out) {
    char *endp = NULL;
    long v;
    if (!s || !*s) return 0;
    v = strtol(s, &endp, 10);
    if (*endp != '\0') return 0;
    *out = (int)v;
    return 1;
}

static int match_device(const MidiDevice *dev, int is_out, const char *spec) {
    int count = is_out ? dev->out_count : dev->in_count;
    int idx_1based = 0;
    int i;

    if (!spec || !*spec || count <= 0) return -1;

    /* Pure integer -> 1-based device index (1..count) */
    if (ini_parse_int(spec, &idx_1based)) {
        if (idx_1based >= 1 && idx_1based <= count)
            return idx_1based - 1;
        return -1;
    }

#ifdef _WIN32
    for (i = 0; i < count; i++) {
        if (is_out) {
            MIDIOUTCAPS caps;
            if (midiOutGetDevCaps((UINT)i, &caps, sizeof(caps)) == MMSYSERR_NOERROR &&
                ini_stristr(caps.szPname, spec))
                return i;
        } else {
            MIDIINCAPS caps;
            if (midiInGetDevCaps((UINT)i, &caps, sizeof(caps)) == MMSYSERR_NOERROR &&
                ini_stristr(caps.szPname, spec))
                return i;
        }
    }
#else
    for (i = 0; i < count; i++) {
        const AlsaPort *p = is_out ? &dev->out_ports[i] : &dev->in_ports[i];
        if (ini_strieq(p->addr, spec) || ini_stristr(p->name, spec))
            return i;
    }
#endif
    return -1;
}

int sra_load_ini(const char *path, MidiDevice *dev, AppState *app) {
    FILE *f;
    char  line[256];
    char  in_spec[128]   = "";
    char  out_spec[128]  = "";
    char  ctrl_spec[128] = "";
    int   in_idx, out_idx, ctrl_idx;

    if (!path || !dev || !app) return 0;

    f = fopen(path, "r");
    if (!f) return 0;

    while (fgets(line, sizeof(line), f)) {
        char *hash, *semi, *eq, *key, *val;

        hash = strchr(line, '#');
        if (hash) *hash = '\0';
        semi = strchr(line, ';');
        if (semi) *semi = '\0';

        key = ini_trim(line);
        if (!*key || *key == '[') continue;

        eq = strchr(key, '=');
        if (!eq) continue;
        *eq = '\0';
        key = ini_trim(key);
        val = ini_trim(eq + 1);
        if (!*val) continue;

        if (ini_strieq(key, "midi_in")) {
            snprintf(in_spec, sizeof(in_spec), "%s", val);
        } else if (ini_strieq(key, "midi_out")) {
            snprintf(out_spec, sizeof(out_spec), "%s", val);
        } else if (ini_strieq(key, "midi_ctrl")) {
            snprintf(ctrl_spec, sizeof(ctrl_spec), "%s", val);
        } else if (ini_strieq(key, "midi_ch")) {
            int ch = 0;
            if (ini_parse_int(val, &ch) && (ch == 1 || ch == 4))
                app->melody_channel = ch - 1;
        } else if (ini_strieq(key, "ctrl_offset")) {
            int off = 0;
            if (ini_parse_int(val, &off) && off >= -2 && off <= 2)
                app->ctrl_offset = off;
        } else if (ini_strieq(key, "split_point")) {
            int sp = 0;
            if (ini_parse_int(val, &sp) && sp >= 1 && sp <= 127)
                app->split_point = sp;
        }
    }
    fclose(f);

    in_idx  = match_device(dev, 0, in_spec);
    out_idx = match_device(dev, 1, out_spec);

    if (in_idx >= 0) {
        dev->in_index = in_idx;
#ifdef _WIN32
        midiInGetDevCaps((UINT)in_idx, &dev->in_caps, sizeof(dev->in_caps));
#endif
    }
    if (out_idx >= 0) {
        dev->out_index = out_idx;
#ifdef _WIN32
        midiOutGetDevCaps((UINT)out_idx, &dev->out_caps, sizeof(dev->out_caps));
#endif
    }

    if (ctrl_spec[0] && !ini_strieq(ctrl_spec, "none")) {
        ctrl_idx = match_device(dev, 0, ctrl_spec);
        if (ctrl_idx >= 0) {
            dev->ctrl_index = ctrl_idx;
#ifdef _WIN32
            midiInGetDevCaps((UINT)ctrl_idx, &dev->ctrl_caps,
                             sizeof(dev->ctrl_caps));
#endif
        }
    }

    return (in_idx >= 0 && out_idx >= 0) ? 1 : 0;
}

static void device_save_spec(const MidiDevice *dev, int is_out, int idx,
                             char *buf, size_t buf_sz) {
    if (!buf || buf_sz == 0) return;
    buf[0] = '\0';
    if (!dev || idx < 0) return;
#ifdef _WIN32
    {
        int count = is_out ? dev->out_count : dev->in_count;
        char target[64] = "";
        int i, dup = 0;

        if (idx >= count) return;
        if (is_out) {
            MIDIOUTCAPS caps;
            if (midiOutGetDevCaps((UINT)idx, &caps, sizeof(caps)) != MMSYSERR_NOERROR)
                return;
            snprintf(target, sizeof(target), "%s", caps.szPname);
            for (i = 0; i < count; i++) {
                MIDIOUTCAPS other;
                if (i != idx &&
                    midiOutGetDevCaps((UINT)i, &other, sizeof(other)) == MMSYSERR_NOERROR &&
                    ini_strieq(other.szPname, target)) {
                    dup = 1;
                    break;
                }
            }
        } else {
            MIDIINCAPS caps;
            if (midiInGetDevCaps((UINT)idx, &caps, sizeof(caps)) != MMSYSERR_NOERROR)
                return;
            snprintf(target, sizeof(target), "%s", caps.szPname);
            for (i = 0; i < count; i++) {
                MIDIINCAPS other;
                if (i != idx &&
                    midiInGetDevCaps((UINT)i, &other, sizeof(other)) == MMSYSERR_NOERROR &&
                    ini_strieq(other.szPname, target)) {
                    dup = 1;
                    break;
                }
            }
        }
        /* Use device name when unique; fall back to 1-based index when
           multiple ports share the exact same szPname. */
        if (dup) snprintf(buf, buf_sz, "%d", idx + 1);
        else     snprintf(buf, buf_sz, "%s", target);
    }
#else
    {
        const AlsaPort *ports = is_out ? dev->out_ports : dev->in_ports;
        int count = is_out ? dev->out_count : dev->in_count;
        int i, dup = 0;
        if (idx >= count) return;
        for (i = 0; i < count; i++) {
            if (i != idx && ini_strieq(ports[i].name, ports[idx].name)) {
                dup = 1;
                break;
            }
        }
        /* Use stable device name when unique; fall back to ALSA addr (e.g.
           hw:5,0) when multiple ports share the same name (like VirMIDI). */
        snprintf(buf, buf_sz, "%s", dup ? ports[idx].addr : ports[idx].name);
    }
#endif
}

int sra_save_ini(const char *path, const MidiDevice *dev, const AppState *app) {
    FILE *f;
    char in_spec[64];
    char out_spec[64];
    char ctrl_spec[64];

    if (!path || !dev || !app) return 0;

    f = fopen(path, "w");
    if (!f) return 0;

    device_save_spec(dev, 0, dev->in_index,   in_spec,   sizeof(in_spec));
    device_save_spec(dev, 1, dev->out_index,  out_spec,  sizeof(out_spec));
    device_save_spec(dev, 0, dev->ctrl_index, ctrl_spec, sizeof(ctrl_spec));

    fprintf(f, "# SRA Startup Configuration\n");
    fprintf(f, "midi_in=%s\n",     in_spec);
    fprintf(f, "midi_out=%s\n",    out_spec);
    fprintf(f, "midi_ctrl=%s\n",   ctrl_spec);
    fprintf(f, "midi_ch=%d\n",     app->melody_channel + 1);
    fprintf(f, "ctrl_offset=%d\n", app->ctrl_offset);
    fprintf(f, "split_point=%d\n", app->split_point);

    fclose(f);
    return 1;
}
