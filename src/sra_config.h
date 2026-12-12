#ifndef SRA_CONFIG_H
#define SRA_CONFIG_H

#include "midi_device.h"
#include "sra_ui.h"

/* Load startup configuration from an INI file (`sra.ini` on Linux,
   `srawin.ini` on Windows).
   Applies `midi_ch`, `ctrl_offset`, `split_point`, and any matched `midi_in` / `midi_out` /
   `midi_ctrl` selections onto `dev` and `app`.
   Returns 1 if both `midi_in` and `midi_out` are non-empty and matched
   available devices (caller should auto-start without interactive setup),
   or 0 to fall back to the interactive selection screen. */
int sra_load_ini(const char *path, MidiDevice *dev, AppState *app);

/* Save the current `dev` and `app` selections to `path` (`sra.ini` on
   Linux, `srawin.ini` on Windows) so subsequent launches auto-start.
   Returns 1 on success, 0 on write failure. */
int sra_save_ini(const char *path, const MidiDevice *dev, const AppState *app);

#endif /* SRA_CONFIG_H */
