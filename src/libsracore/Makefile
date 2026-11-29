# libsracore/Makefile
# Builds libsracore.a (static) and optionally libsracore.so (shared, Linux only).
#
# Contents: the real-time arranger engine (sracore_*) plus the style-file
# format readers (smf.c / stl.c / sty.c) used by the stl2mid and sty2mid
# tools in ../Makefile.
#
# Usage:
#   make              — build libsracore.a (default)
#   make static       — build libsracore.a
#   make shared       — build libsracore.so  (Linux only)
#   make both         — build both            (Linux only)
#   make clean        — remove all build artefacts
#
# CC is inherited from the parent make
# (supports BITS=32 → i686-w64-mingw32-gcc without changes here).

CC     ?= gcc
CFLAGS  = -Wall -Wextra -O2 -std=gnu99
AR      = ar
ARFLAGS = rcs

# ── Sources ─────────────────────────────────────────────────────────
# Arranger engine (sracore_*) and file-format readers (smf/stl/sty) are
# kept as separate groups so each only depends on its own headers.
SRCS_CORE = sracore.c \
            sracore_chord.c \
            sracore_style.c \
            sracore_engine.c

SRCS_FMT  = smf.c \
            stl.c \
            sty.c

SRCS = $(SRCS_CORE) $(SRCS_FMT)

HDRS_CORE = sracore.h sracore_private.h
HDRS_FMT  = smf.h stl.h sty.h sty_ntt_tb.h

OBJS_CORE_STATIC = $(SRCS_CORE:.c=.o)
OBJS_FMT_STATIC  = $(SRCS_FMT:.c=.o)
OBJS_CORE_SHARED = $(SRCS_CORE:.c=.pic.o)
OBJS_FMT_SHARED  = $(SRCS_FMT:.c=.pic.o)

OBJS_STATIC = $(OBJS_CORE_STATIC) $(OBJS_FMT_STATIC)
OBJS_SHARED = $(OBJS_CORE_SHARED) $(OBJS_FMT_SHARED)

# ────────────────────────────────────────────────────────────────────
.PHONY: all static shared both clean

all: static

static: libsracore.a

shared: libsracore.so

both: libsracore.a libsracore.so

# ── Static archive ───────────────────────────────────────────────────
libsracore.a: $(OBJS_STATIC)
	$(AR) $(ARFLAGS) $@ $^
	@echo "  AR  $@"

# ── Shared library (Linux) ───────────────────────────────────────────
libsracore.so: $(OBJS_SHARED)
	@echo "  LD  $@"
	$(CC) -shared $(OBJS_SHARED) -o $@

# ── Pattern rules ────────────────────────────────────────────────────
$(OBJS_CORE_STATIC): %.o: %.c $(HDRS_CORE)
	@echo "  CC      $<"
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJS_FMT_STATIC): %.o: %.c $(HDRS_FMT)
	@echo "  CC      $<"
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJS_CORE_SHARED): %.pic.o: %.c $(HDRS_CORE)
	@echo "  CC(pic) $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

$(OBJS_FMT_SHARED): %.pic.o: %.c $(HDRS_FMT)
	@echo "  CC(pic) $<"
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

# sracore_style.c converts .STL / .STY in memory, so it also depends on
# the format readers' headers.
sracore_style.o sracore_style.pic.o: $(HDRS_FMT)

# ── Clean ────────────────────────────────────────────────────────────
clean:
	rm -f $(OBJS_STATIC) $(OBJS_SHARED) libsracore.a libsracore.so
