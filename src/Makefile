# SRA/src/Makefile — cross-platform build for srawin.exe (Windows) / sra (Linux)
#
# Usage:
#   make                  — build sra + stl2mid + sty2mid (static link)
#   make sra              — build only the arranger executable
#   make tools            — build only stl2mid / sty2mid
#   make LINK=shared      — build, dynamic link against libsracore (Linux only)
#   make BITS=32          — build 32-bit Windows executable (MinGW-w64)
#   make run              — build and launch (from ../build/)
#   make clean            — remove all build artefacts
#   make clean-lib        — remove only the library artefacts
#
# Linux dynamic linking (LINK=shared):
#   Produces libsracore.so; copied to ../build/ with RPATH=$ORIGIN embedded.
#   Run 'make clean-lib' before switching between static and shared.
#
# Windows 32-bit: requires i686-w64-mingw32-gcc in PATH.
#   make BITS=32
#   make BITS=32 LDFLAGS="-mwindows -static-libgcc"  (no DLL dependency)
#
# Requires on Linux:  gcc, libasound-dev (ALSA), and build-essential.
# Requires on Windows: MinGW-w64 in PATH.

# ── Compiler selection (Windows only) ───────────────────────────────
# BITS=32 → i686-w64-mingw32-gcc;  default → system gcc (64-bit)
ifeq ($(OS),Windows_NT)
    ifeq ($(BITS),32)
        CC = i686-w64-mingw32-gcc
    else
        CC = gcc
    endif
else
    CC = gcc
endif

CFLAGS  = -Wall -Wextra -O2 -std=gnu99 -I.

LIBDIR         = libsracore
LIB            = $(LIBDIR)/libsracore.a
LIBMAKE_TARGET = all
OUTDIR         = ../build

# ── Platform detection ───────────────────────────────────────────────
ifeq ($(OS),Windows_NT)
    PLATFORM    = win
    TARGET      = $(OUTDIR)/srawin.exe
    EXE         = .exe
    LDFLAGS     = -mwindows
    LIBS        = -L$(LIBDIR) -lsracore -lwinmm
    SRCS_PLAT   = midi_device_win.c \
                  sra_engine_win.c  \
                  sra_ui_win.c      \
                  srawin.c
    RUN_CMD     = cd $(OUTDIR) && ./srawin.exe
else
    PLATFORM    = linux
    TARGET      = $(OUTDIR)/sra
    EXE         =
    LDFLAGS     =
    LIBS        = -L$(LIBDIR) -lsracore -lasound -lpthread
    SRCS_PLAT   = midi_device_linux.c \
                  sra_engine_linux.c  \
                  sra_ui_linux.c      \
                  sramain.c
    RUN_CMD     = cd $(OUTDIR) && ./sra
endif

# ── Dynamic linking (Linux only) ────────────────────────────────────
ifneq ($(OS),Windows_NT)
LINK ?= static
ifeq ($(LINK),shared)
    LIB            = $(LIBDIR)/libsracore.so
    LIBMAKE_TARGET = shared
    LDFLAGS       += -Wl,-rpath,\$$ORIGIN
    SHARED_COPY    = $(OUTDIR)/libsracore.so
endif
endif

# ── Sources ──────────────────────────────────────────────────────────
SRCS_COMMON = midi_msg.c sra_config.c
SRCS        = $(SRCS_COMMON) $(SRCS_PLAT)
OBJS        = $(SRCS:.c=.o)

# ── Command-line tools ───────────────────────────────────────────────
# Standalone converters built from the same libsracore (smf/stl/sty).
# They need no MIDI device, so they link neither winmm nor ALSA.
TOOL_SRCS   = stl2mid.c sty2mid.c
TOOL_OBJS   = $(TOOL_SRCS:.c=.o)
TOOLS       = $(OUTDIR)/stl2mid$(EXE) $(OUTDIR)/sty2mid$(EXE)
TOOL_LIBS   = -L$(LIBDIR) -lsracore
ifeq ($(PLATFORM),win)
    TOOL_LDFLAGS =                 # console apps: no -mwindows
else
    TOOL_LDFLAGS = $(LDFLAGS)      # picks up -Wl,-rpath,$ORIGIN when LINK=shared
endif

# ────────────────────────────────────────────────────────────────────
.PHONY: all sra tools libsracore run clean clean-lib

all:   libsracore $(TARGET) $(TOOLS)

sra:   libsracore $(TARGET)
tools: libsracore $(TOOLS)

# ── Sub-make for libsracore ──────────────────────────────────────────
libsracore:
	$(MAKE) -C $(LIBDIR) $(LIBMAKE_TARGET) CC="$(CC)"

# ── Link ─────────────────────────────────────────────────────────────
$(TARGET): $(OBJS) $(LIB) $(SHARED_COPY) | $(OUTDIR)
	@echo "  LD  $@"
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@

# ── Shared library copy (LINK=shared only; SHARED_COPY is empty else) ─
ifdef SHARED_COPY
$(SHARED_COPY): $(LIB) | $(OUTDIR)
	@echo "  CP  $@"
	cp $(LIB) $@
endif

# ── Link (tools) ─────────────────────────────────────────────────────
$(OUTDIR)/stl2mid$(EXE): stl2mid.o $(LIB) $(SHARED_COPY) | $(OUTDIR)
	@echo "  LD  $@"
	$(CC) $(TOOL_LDFLAGS) stl2mid.o $(TOOL_LIBS) -o $@

$(OUTDIR)/sty2mid$(EXE): sty2mid.o $(LIB) $(SHARED_COPY) | $(OUTDIR)
	@echo "  LD  $@"
	$(CC) $(TOOL_LDFLAGS) sty2mid.o $(TOOL_LIBS) -o $@

$(OUTDIR):
	mkdir -p $@

# ── Compile rules ────────────────────────────────────────────────────
%.o: %.c
	@echo "  CC  $<"
	$(CC) $(CFLAGS) -c $< -o $@

# ── Compile rules (tools) ────────────────────────────────────────────
# stl2mid.c / sty2mid.c include "smf.h" / "stl.h" / "sty.h" unqualified.
$(TOOL_OBJS): %.o: %.c
	@echo "  CC  $<"
	$(CC) $(CFLAGS) -I$(LIBDIR) -c $< -o $@

# ── Per-file header dependencies (common) ────────────────────────────
midi_msg.o: midi_msg.c midi_msg.h sra_engine.h \
            $(LIBDIR)/sracore.h

stl2mid.o:  stl2mid.c $(LIBDIR)/smf.h $(LIBDIR)/stl.h
sty2mid.o:  sty2mid.c $(LIBDIR)/smf.h $(LIBDIR)/sty.h

# ── Per-file header dependencies (Windows) ───────────────────────────
ifeq ($(PLATFORM),win)
midi_device_win.o: midi_device_win.c midi_device.h sra_types.h

sra_engine_win.o:  sra_engine_win.c sra_engine.h midi_device.h \
                   midi_msg.h $(LIBDIR)/sracore.h

sra_ui_win.o:      sra_ui_win.c sra_ui.h midi_device.h sra_types.h \
                   $(LIBDIR)/sracore.h

srawin.o:          srawin.c sra_types.h midi_device.h midi_msg.h \
                   sra_ui.h sra_engine.h
endif

# ── Per-file header dependencies (Linux) ─────────────────────────────
ifeq ($(PLATFORM),linux)
midi_device_linux.o: midi_device_linux.c midi_device.h sra_types.h

sra_engine_linux.o:  sra_engine_linux.c sra_engine.h midi_device.h \
                     midi_msg.h sra_ui.h $(LIBDIR)/sracore.h

sra_ui_linux.o:      sra_ui_linux.c sra_ui.h midi_device.h sra_types.h \
                     $(LIBDIR)/sracore.h

sramain.o:           sramain.c sra_types.h midi_device.h \
                     sra_ui.h sra_engine.h
endif

# ── Run ──────────────────────────────────────────────────────────────
# Launches from build/ so the executable finds style0.mid and sra_init.hex.
run: all
	$(RUN_CMD)

# ── Clean ────────────────────────────────────────────────────────────
clean: clean-lib
	rm -f $(OBJS) $(TOOL_OBJS) $(TARGET) $(TOOLS)
ifneq ($(PLATFORM),win)
	rm -f $(OUTDIR)/libsracore.so   # also clears a stale LINK=shared copy
endif

clean-lib:
	$(MAKE) -C $(LIBDIR) clean
