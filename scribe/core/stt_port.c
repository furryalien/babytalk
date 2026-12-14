#include "stt_port.h"

#include <stdlib.h>
#include <string.h>

#include "citrinet_tables.h"
#include "mmrt.h"
#include "stt_core.h"

struct stt_port {
    mmrt_model_t m;
    size_t bytes;
    int int4;
    int use_lm;
    ctc_lm_t lm;
    ctc_beam_opts_t beam;
};

static void *al(size_t n)
{
    void *p = NULL;
    // 16-byte alignment, as on the board (the kernels assume it)
    return posix_memalign(&p, 16, n ? (n + 15) & ~(size_t)15 : 16) ? NULL : p;
}
static void fr(void *p) { free(p); }

stt_port_t *stt_port_open(const void *image, size_t size)
{
    stt_port_t *e = (stt_port_t *)calloc(1, sizeof(*e));
    if (!e) return NULL;
    if (size < sizeof(mmrt_header_t) || mmrt_open(&e->m, image, size)) {
        free(e);
        return NULL;
    }
    e->bytes = e->m.hdr->blob_off + e->m.hdr->blob_size;
    for (uint32_t i = 0; i < e->m.hdr->n_ops; i++) e->int4 |= e->m.ops[i].wfmt == MMRT_W_CB4;
    return e;
}

void stt_port_close(stt_port_t *e)
{
    if (!e) return;
    mmrt_close(&e->m, fr);
    free(e);
}

int stt_port_set_lm(stt_port_t *e, const void *img, size_t size, const ctc_beam_opts_t *opts)
{
    e->use_lm = 0;
    if (opts) e->beam = *opts;
    else ctc_beam_defaults(&e->beam);
    if (!img) return 0;
    if (ctc_lm_open(&e->lm, img, size)) return -1;
    e->use_lm = 1;
    return 0;
}

const char *stt_port_format(stt_port_t *e, size_t *bytes)
{
    if (bytes) *bytes = e->bytes;
    return e->int4 ? "int4" : "int8";
}

int stt_port_run(stt_port_t *e, const int16_t *pcm, int n, char *text, size_t cap)
{
    if (cap) text[0] = 0;
    const int T = stt_num_frames(n);
    if (n < MEL_HOP || T > 4 * STT_WIN_FRAMES) return -4;
    float *feats = (float *)al(sizeof(float) * (size_t)T * MEL_N);
    float *scratch = (float *)al(sizeof(float) * stt_scratch_floats());
    int16_t *q16 = (int16_t *)al((size_t)T * MEL_N * 2);
    int8_t *q8 = (int8_t *)al((size_t)T * MEL_N);
    int rc = -3;
    if (feats && scratch && q16 && q8) {
        stt_features(pcm, n, feats, scratch);
        stt_fill_quant(feats, T, q16, T, e->m.tensors[e->m.hdr->input].exp);
        for (int i = 0; i < T * MEL_N; i++) q8[i] = (int8_t)(q16[i] > 127 ? 127 : (q16[i] < -128 ? -128 : q16[i]));
        int T_out = 0;
        const int8_t *y = mmrt_run(&e->m, q8, T, &T_out, al, fr);
        rc = -5;
        if (y) {
            const int C = e->m.tensors[e->m.hdr->output].channels, V = (int)e->m.hdr->out_valid;
            if (e->use_lm) {
                rc = ctc_beam(y, T_out, C, VOCAB_N, e->m.tensors[e->m.hdr->output].exp, VOCAB, &e->lm, &e->beam,
                              text, cap) < 0 ? -3 : 0;
                goto out;
            }
            int16_t *wide = (int16_t *)al((size_t)T_out * V * 2);
            rc = -3;
            if (wide) {
                for (int t = 0; t < T_out; t++)
                    for (int v = 0; v < V; v++) wide[t * V + v] = y[t * C + v];
                stt_ctc_greedy(wide, T_out, VOCAB_N, VOCAB, text, cap);
                fr(wide);
                rc = 0;
            }
        }
    }
out:
    fr(feats);
    fr(scratch);
    fr(q16);
    fr(q8);
    return rc;
}
