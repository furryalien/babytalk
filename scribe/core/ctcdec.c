#include "ctcdec.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NEG (-1e30f)
#define LN10 2.302585093f
#define PART_MAX 32
#define MAX_BEAM 64
#define MAX_VOCAB 1100

// ---- language model ---------------------------------------------------------------------

int ctc_lm_open(ctc_lm_t *lm, const void *img, size_t size)
{
    const uint8_t *p = (const uint8_t *)img;
    memset(lm, 0, sizeof(*lm));
    if (!p || size < 16 || memcmp(p, "SLM1", 4) || ((uintptr_t)p & 3)) return -1;
    uint32_t n, nb;
    memcpy(&n, p + 4, 4);
    memcpy(&nb, p + 8, 4);
    if (n == 0 || n > 4000000 || nb > 64000000) return -1;
    size_t at = 16;
    if (at + 4 * ((size_t)n + 1) > size) return -1;
    lm->word_off = (const uint32_t *)(p + at);
    at += 4 * ((size_t)n + 1);
    size_t text_n = lm->word_off[n];
    if (lm->word_off[0] != 0 || at + text_n > size) return -1;
    lm->text = (const char *)(p + at);
    at = (at + text_n + 3) & ~(size_t)3;
    lm->uni = (const int16_t *)(p + at);
    at += 2 * (size_t)n;
    lm->bo = (const int16_t *)(p + at);
    at = (at + 2 * ((size_t)n + 1) + 3) & ~(size_t)3;
    lm->bi_off = (const uint32_t *)(p + at);
    at += 4 * ((size_t)n + 2);
    lm->bi_w = (const uint32_t *)(p + at);
    at += 4 * (size_t)nb;
    lm->bi_lp = (const int16_t *)(p + at);
    at += 2 * (size_t)nb;
    if (at + 4 > size) return -1;
    memcpy(&lm->end_uni, p + at, 2);
    memcpy(&lm->unk, p + at + 2, 2);
    if (lm->bi_off[n + 1] != nb) return -1;
    for (uint32_t i = 0; i < n; i++)
        if (lm->word_off[i] > lm->word_off[i + 1]) return -1;
    lm->n_words = n;
    lm->n_bigrams = nb;
    return 0;
}

static int cmp_word(const ctc_lm_t *lm, uint32_t i, const char *w, size_t len)
{
    const char *s = lm->text + lm->word_off[i];
    size_t sl = lm->word_off[i + 1] - lm->word_off[i];
    int c = memcmp(s, w, sl < len ? sl : len);
    if (c) return c;
    return sl < len ? -1 : sl > len;
}

// first word >= w
static uint32_t lower_bound(const ctc_lm_t *lm, const char *w, size_t len)
{
    uint32_t lo = 0, hi = lm->n_words;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (cmp_word(lm, mid, w, len) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

int ctc_lm_word(const ctc_lm_t *lm, const char *w, size_t len)
{
    uint32_t i = lower_bound(lm, w, len);
    return i < lm->n_words && cmp_word(lm, i, w, len) == 0 ? (int)i : -1;
}

// some word starts with w
static int lm_prefix(const ctc_lm_t *lm, const char *w, size_t len)
{
    uint32_t i = lower_bound(lm, w, len);
    if (i >= lm->n_words) return 0;
    size_t sl = lm->word_off[i + 1] - lm->word_off[i];
    return sl >= len && memcmp(lm->text + lm->word_off[i], w, len) == 0;
}

float ctc_lm_logp(const ctc_lm_t *lm, int prev, int w)
{
    const uint32_t n = lm->n_words;
    const float wu = (w == (int)n ? lm->end_uni : lm->uni[w]) / 1024.0f;
    if (prev < -1 || prev >= (int)n) return wu;  // after an unknown word: unigram
    const uint32_t row = prev < 0 ? n : (uint32_t)prev;
    uint32_t lo = lm->bi_off[row], hi = lm->bi_off[row + 1];
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (lm->bi_w[mid] < (uint32_t)w) lo = mid + 1;
        else hi = mid;
    }
    if (lo < lm->bi_off[row + 1] && lm->bi_w[lo] == (uint32_t)w) return lm->bi_lp[lo] / 1024.0f;
    return lm->bo[row] / 1024.0f + wu;
}

// ---- beam search ------------------------------------------------------------------------

void ctc_beam_defaults(ctc_beam_opts_t *o)
{
    // tuned on Harvard sentences (scribe/README.md): a light LM weight, a firm penalty for
    // non-words, and a word bonus so the LM doesn't merge words to save on word costs
    o->beam = 16;
    o->alpha = 0.5f;
    o->beta = 3.0f;
    o->unk = -10.0f;
    o->prune = -10.0f;
}

enum { K_WORD, K_CONT, K_APOS, K_SKIP };

typedef struct {
    int32_t parent;
    int16_t tok;
} node_t;

typedef struct {
    int node;        // last piece (-1: nothing yet)
    int last;        // last emitted piece, for CTC's repeat rule (-1: none)
    float pb, pnb;   // log P(ending in blank), log P(ending in a piece)
    float lm;        // language-model score of the finished words (natural log, weighted)
    float part_pen;  // penalty while the unfinished word is no word's beginning
    int prev;        // last finished word's id; -1 start of line; -2 an unknown word
    int glue;        // the last piece was an apostrophe: the next one continues the word
    int part_len;    // the unfinished word
    char part[PART_MAX];
} beam_t;

typedef struct {
    int from;     // beam index
    int tok;      // -1: same text as beam `from`; else the piece added
    float pb, pnb;
    float score;
} cand_t;

static float lse(float a, float b)
{
    if (a < b) {
        float t = a;
        a = b;
        b = t;
    }
    if (b <= NEG) return a;
    return a + log1pf(expf(b - a));
}


static float word_score(const ctc_lm_t *lm, const ctc_beam_opts_t *o, int prev, const char *w, int len,
                        int *id)
{
    *id = len < PART_MAX ? ctc_lm_word(lm, w, (size_t)len) : -1;
    if (*id < 0) {
        *id = -2;
        return o->alpha * LN10 * (lm->unk / 1024.0f) + o->unk + o->beta;
    }
    return o->alpha * LN10 * ctc_lm_logp(lm, prev < -1 ? -2 : prev, *id) + o->beta;
}

// beam b plus piece c: the new LM state in *nb (pb / pnb left for the caller)
static void extend(const beam_t *b, int c, int kind, const char *piece, int plen, const ctc_lm_t *lm,
                   const ctc_beam_opts_t *o, beam_t *nb)
{
    *nb = *b;
    nb->last = c;
    nb->glue = kind == K_APOS;
    if (!lm) return;
    int cont = kind == K_CONT || kind == K_APOS || b->glue;
    if (!cont || b->part_len == 0) {
        if (b->part_len > 0) {
            int id;
            nb->lm += word_score(lm, o, b->prev, b->part, b->part_len, &id);
            nb->prev = id;
        }
        nb->part_len = 0;
        nb->part_pen = 0;
    }
    if (nb->part_len + plen < PART_MAX) {
        memcpy(nb->part + nb->part_len, piece, (size_t)plen);
        nb->part_len += plen;
        if (nb->part_pen == 0 && !lm_prefix(lm, nb->part, (size_t)nb->part_len)) nb->part_pen = o->unk;
    } else {
        nb->part_len = PART_MAX - 1;  // too long for any word: stays unknown
        nb->part_pen = o->unk;
    }
}

static int by_score(const void *a, const void *b)
{
    float x = ((const cand_t *)a)->score, y = ((const cand_t *)b)->score;
    return x < y ? 1 : x > y ? -1 : 0;
}

static int detok(const node_t *nodes, int node, const char *const *vocab, char *out, size_t cap)
{
    int n = 0;
    for (int i = node; i >= 0; i = nodes[i].parent) n++;
    int16_t *toks = (int16_t *)malloc(sizeof(int16_t) * (size_t)(n ? n : 1));
    if (!toks) return -1;
    for (int i = node, k = n; i >= 0; i = nodes[i].parent) toks[--k] = nodes[i].tok;
    // the same spacing rules as stt_ctc_greedy
    size_t len = 0;
    int glue = 0;
    out[0] = 0;
    for (int k = 0; k < n; k++) {
        const char *tok = vocab[toks[k]];
        size_t tl = strlen(tok);
        const char *piece = tok;
        int space = len > 0 && !glue;
        if (tl > 2 && tok[0] == '#' && tok[1] == '#') {
            piece = tok + 2;
            space = 0;
        }
        glue = strcmp(tok, "'") == 0;
        if (glue) space = 0;
        size_t pl = strlen(piece);
        if (len + space + pl + 1 > cap) break;
        if (space) out[len++] = ' ';
        memcpy(out + len, piece, pl);
        len += pl;
        out[len] = 0;
    }
    free(toks);
    return (int)len;
}

int ctc_beam(const int8_t *y, int frames, int stride, int vocab_n, int exp, const char *const *vocab,
             const ctc_lm_t *lm, const ctc_beam_opts_t *opts, char *out, size_t cap)
{
    ctc_beam_opts_t o;
    if (opts) o = *opts;
    else ctc_beam_defaults(&o);
    if (o.beam < 1) o.beam = 1;
    if (o.beam > MAX_BEAM) o.beam = MAX_BEAM;
    if (cap) out[0] = 0;
    if (vocab_n + 1 > MAX_VOCAB || cap == 0) return -1;
    const int V = vocab_n + 1, blank = vocab_n, B = o.beam;
    const float scale = ldexpf(1.0f, exp);  // MMRT: value = q * 2^exp

    // piece kinds and texts
    uint8_t *kind = (uint8_t *)malloc((size_t)V);
    const char **piece = (const char **)malloc(sizeof(char *) * (size_t)V);
    int *plen = (int *)malloc(sizeof(int) * (size_t)V);
    float *lp = (float *)malloc(sizeof(float) * (size_t)V);
    int *live = (int *)malloc(sizeof(int) * (size_t)V);
    beam_t *beams = (beam_t *)malloc(sizeof(beam_t) * (size_t)B);
    beam_t *next = (beam_t *)malloc(sizeof(beam_t) * (size_t)B);
    cand_t *cand = (cand_t *)malloc(sizeof(cand_t) * (size_t)B * (size_t)(V + 1));
    int node_cap = frames * B + 16, n_nodes = 0;
    node_t *nodes = (node_t *)malloc(sizeof(node_t) * (size_t)node_cap);
    int rc = -1;
    if (!kind || !piece || !plen || !lp || !live || !beams || !next || !cand || !nodes) goto done;
    for (int c = 0; c < vocab_n; c++) {
        const char *t = vocab[c];
        size_t tl = strlen(t);
        kind[c] = K_WORD;
        piece[c] = t;
        if (tl >= 2 && t[0] == '[' && t[tl - 1] == ']') kind[c] = K_SKIP;
        else if (tl > 2 && t[0] == '#' && t[1] == '#') {
            kind[c] = K_CONT;
            piece[c] = t + 2;
        } else if (strcmp(t, "'") == 0) kind[c] = K_APOS;
        plen[c] = (int)strlen(piece[c]);
    }
    kind[blank] = K_SKIP;

    int nb = 1;
    memset(&beams[0], 0, sizeof(beam_t));
    beams[0].node = -1;
    beams[0].last = -1;
    beams[0].pb = 0;
    beams[0].pnb = NEG;
    beams[0].prev = -1;

    for (int t = 0; t < frames; t++) {
        const int8_t *row = y + (size_t)t * stride;
        float mx = NEG;
        for (int c = 0; c < V; c++) {
            lp[c] = row[c] * scale;
            if (lp[c] > mx) mx = lp[c];
        }
        float sum = 0;
        for (int c = 0; c < V; c++) sum += expf(lp[c] - mx);
        const float norm = mx + logf(sum);
        int n_live = 0;
        for (int c = 0; c < V; c++) {
            lp[c] -= norm;
            if (c != blank && kind[c] != K_SKIP && lp[c] > o.prune) live[n_live++] = c;
        }

        // same text as before: blank, or the last piece repeated (collapses)
        int nc = 0;
        for (int b = 0; b < nb; b++) {
            const beam_t *s = &beams[b];
            cand_t *k = &cand[nc++];
            k->from = b;
            k->tok = -1;
            k->pb = lse(s->pb, s->pnb) + lp[blank];
            k->pnb = s->last >= 0 ? s->pnb + lp[s->last] : NEG;
        }
        // one piece longer
        for (int b = 0; b < nb; b++) {
            const beam_t *s = &beams[b];
            for (int i = 0; i < n_live; i++) {
                const int c = live[i];
                // after a repeat, only a blank-separated copy is new text
                const float p = c == s->last ? s->pb + lp[c] : lse(s->pb, s->pnb) + lp[c];
                if (p <= NEG) continue;
                // the same text as a beam that already ends in this piece: merge into it
                int merged = 0;
                for (int b2 = 0; b2 < nb; b2++) {
                    const beam_t *s2 = &beams[b2];
                    if (s2->node >= 0 && nodes[s2->node].parent == s->node && nodes[s2->node].tok == c) {
                        cand[b2].pnb = lse(cand[b2].pnb, p);
                        merged = 1;
                        break;
                    }
                }
                if (merged) continue;
                cand_t *k = &cand[nc++];
                k->from = b;
                k->tok = c;
                k->pb = NEG;
                k->pnb = p;
            }
        }
        // score: acoustic + language model (extensions get their LM change now)
        for (int i = 0; i < nc; i++) {
            cand_t *k = &cand[i];
            const beam_t *s = &beams[k->from];
            float lmv = s->lm + s->part_pen;
            if (k->tok >= 0 && lm) {
                beam_t tmp;
                extend(s, k->tok, kind[k->tok], piece[k->tok], plen[k->tok], lm, &o, &tmp);
                lmv = tmp.lm + tmp.part_pen;
            }
            k->score = lse(k->pb, k->pnb) + lmv;
        }
        qsort(cand, (size_t)nc, sizeof(cand_t), by_score);
        int nn = 0;
        for (int i = 0; i < nc && nn < B; i++) {
            const cand_t *k = &cand[i];
            if (k->score <= NEG / 2) break;
            const beam_t *s = &beams[k->from];
            beam_t *d = &next[nn++];
            if (k->tok < 0) {
                *d = *s;
            } else {
                extend(s, k->tok, kind[k->tok], piece[k->tok], plen[k->tok], lm, &o, d);
                if (n_nodes == node_cap) {
                    node_cap *= 2;
                    node_t *g = (node_t *)realloc(nodes, sizeof(node_t) * (size_t)node_cap);
                    if (!g) goto done;
                    nodes = g;
                }
                nodes[n_nodes].parent = s->node;
                nodes[n_nodes].tok = (int16_t)k->tok;
                d->node = n_nodes++;
            }
            d->pb = k->pb;
            d->pnb = k->pnb;
        }
        if (nn == 0) break;
        beam_t *sw = beams;
        beams = next;
        next = sw;
        nb = nn;
    }

    // finish each line: its last word, and the end of the sentence
    int best = 0;
    float best_s = NEG;
    for (int b = 0; b < nb; b++) {
        beam_t *s = &beams[b];
        float sc = lse(s->pb, s->pnb) + s->lm;
        if (lm) {
            int prev = s->prev;
            if (s->part_len > 0) sc += word_score(lm, &o, s->prev, s->part, s->part_len, &prev);
            sc += o.alpha * LN10 * ctc_lm_logp(lm, prev < -1 ? -2 : prev, (int)lm->n_words);
        }
        if (sc > best_s) {
            best_s = sc;
            best = b;
        }
    }
    rc = detok(nodes, beams[best].node, vocab, out, cap);

done:
    free(kind);
    free(piece);
    free(plen);
    free(lp);
    free(live);
    free(beams);
    free(next);
    free(cand);
    free(nodes);
    return rc;
}
