// CTC beam search with a word language model, for Citrinet's WordPiece outputs.
//
// Greedy CTC (stt_ctc_greedy) takes the likeliest piece in every 80 ms frame, so it spells
// words the way they sound ("helllo", "prty"). The beam search keeps the likeliest few
// spellings instead, and scores each finished word with a word-pair (bigram) language model
// built from LibriSpeech's (lm/mklm.py): spellings that are words, in likely orders, win.
// Plain C, no allocation beyond the call's own work space, so the board runs it too.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// A .slm image (lm/mklm.py), read in place: keep the image alive while it is in use.
typedef struct {
    uint32_t n_words, n_bigrams;
    const uint32_t *word_off;  // [n_words + 1] into text
    const char *text;          // the words, sorted bytewise, concatenated
    const int16_t *uni;        // [n_words] log10 P(w) * 1024
    const int16_t *bo;         // [n_words + 1] log10 backoff * 1024; [n_words] = <s>
    const uint32_t *bi_off;    // [n_words + 2] rows: words, then <s>
    const uint32_t *bi_w;      // [n_bigrams] second word (n_words = </s>)
    const int16_t *bi_lp;      // [n_bigrams] log10 P(w2 | w1) * 1024
    int16_t end_uni, unk;      // log10 P(</s>), log10 P(<unk>), * 1024
} ctc_lm_t;

// 0 if img is a valid .slm image.
int ctc_lm_open(ctc_lm_t *lm, const void *img, size_t size);

// Word id of w (len bytes, lowercase), or -1.
int ctc_lm_word(const ctc_lm_t *lm, const char *w, size_t len);

// log10 P(w | prev), prev a word id or -1 for the start of a line; w = n_words for </s>.
float ctc_lm_logp(const ctc_lm_t *lm, int prev, int w);

typedef struct {
    int beam;           // spellings kept per frame (default 16, at most 64)
    float alpha;        // weight of the language model against the acoustic model
    float beta;         // bonus per word (offsets the LM's pull toward fewer words)
    float unk;          // extra penalty (natural log) for a word the LM doesn't know
    float prune;        // ignore pieces less likely than this (natural log) in a frame
} ctc_beam_opts_t;

void ctc_beam_defaults(ctc_beam_opts_t *o);

// Decode int8 logits y[frames][stride] (value = q * 2^exp, MMRT's convention; the first vocab_n + 1 columns
// valid, blank = vocab_n) into text (NUL-terminated, truncated to cap). lm may be NULL
// (beam search alone). Returns the text length, or -1 out of memory.
int ctc_beam(const int8_t *y, int frames, int stride, int vocab_n, int exp, const char *const *vocab,
             const ctc_lm_t *lm, const ctc_beam_opts_t *o, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
