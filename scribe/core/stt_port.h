// Speech to text off the ESP32 (Android, Linux, macOS): the same front end, MMRT model and
// CTC decoder as components/stt_engine, with plain malloc and the model image in memory
// (a file read or mapped by the caller). MMRT's portable C kernels: the same transcripts
// as the board's, bit for bit (mmrt_port.c is checked against mmrt_ref.c).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ctcdec.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct stt_port stt_port_t;

// Bind to a .mmrt image (not copied: keep it alive until stt_port_close). NULL if it is not
// a model image.
stt_port_t *stt_port_open(const void *image, size_t size);
void stt_port_close(stt_port_t *e);

// Transcribe n samples of 16 kHz mono PCM (0.01 s .. 64 s). 0 on success, -3 out of memory,
// -4 a clip too short or long, -5 the model failed.
int stt_port_run(stt_port_t *e, const int16_t *pcm, int n, char *text, size_t cap);

// Decode with a word language model (a .slm image, lm/mklm.py; not copied: keep it alive)
// and beam search instead of greedy CTC. NULL goes back to greedy. opts NULL: defaults.
// 0 on success, -1 if img is not a .slm image.
int stt_port_set_lm(stt_port_t *e, const void *img, size_t size, const ctc_beam_opts_t *opts);

// Format and size of the model ("int8" / "int4"), for an about box.
const char *stt_port_format(stt_port_t *e, size_t *bytes);

#ifdef __cplusplus
}
#endif
