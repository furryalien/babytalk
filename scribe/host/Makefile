# BabyTalk Scribe on a computer (Linux, macOS): the shared core with MMRT's portable kernels.
#   make            scribe_host: transcribe WAVs or a live stream into day files
#   make check      headless self-tests of the core (no model needed)
#   make demo       transcribe a WAV with the default model (WAV=...)
R      := ../..
CORE   := ../core
CC     ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -Wall -Wextra -std=gnu11 -I$(CORE) -I$(R)/mmrt -I$(R)/stt/main -pthread
LDLIBS += -lm -pthread

CORE_SRCS := $(CORE)/seg.c $(CORE)/tfile.c $(CORE)/cfg.c $(CORE)/scribe.c
STT_SRCS  := $(CORE)/stt_port.c $(CORE)/ctcdec.c $(R)/stt/main/stt_core.c $(R)/mmrt/mmrt.c $(R)/mmrt/mmrt_ref.c $(R)/mmrt/mmrt_port.c
MODEL     ?= $(R)/models/citrinet256_noisy_int4.mmrt

all: scribe_host selftest

scribe_host: scribe_host.c $(CORE_SRCS) $(STT_SRCS) $(wildcard $(CORE)/*.h)
	$(CC) $(CFLAGS) -o $@ scribe_host.c $(CORE_SRCS) $(STT_SRCS) $(LDLIBS)

selftest: selftest.c $(CORE_SRCS) $(CORE)/ctcdec.c $(wildcard $(CORE)/*.h)
	$(CC) $(CFLAGS) -fsanitize=address,undefined -o $@ selftest.c $(CORE_SRCS) $(CORE)/ctcdec.c $(LDLIBS)

check: selftest
	./selftest

demo: scribe_host
	./scribe_host --model $(MODEL) --out demo_out --start "2026-12-14 09:00:00" --stats $(WAV)

clean:
	rm -rf scribe_host selftest demo_out

.PHONY: all check demo clean
