#include <math.h>
#include <string.h>
#include "gru.h"

static inline float sigmoidf_(float x) { return 1.f / (1.f + expf(-x)); }

void gru_reset(gru_state_t *s) { memset(s->h, 0, sizeof s->h); }

/* PyTorch GRU semantics (gate order r, z, n):
 *   r  = sig(W_ir x + b_ir + W_hr h + b_hr)
 *   z  = sig(W_iz x + b_iz + W_hz h + b_hz)
 *   n  = tanh(W_in x + b_in + r * (W_hn h + b_hn))
 *   h' = (1 - z) * n + z * h
 */
float gru_step(gru_state_t *s, const float x_raw[GRU_IN])
{
    float x[GRU_IN];
    for (int k = 0; k < GRU_IN; k++)
        x[k] = (x_raw[k] - GRU_X_MEAN[k]) / GRU_X_STD[k];

    float gi[3 * GRU_H], gh[3 * GRU_H];
    for (int r = 0; r < 3 * GRU_H; r++) {
        float a = GRU_B_IH[r];
        for (int k = 0; k < GRU_IN; k++) a += GRU_W_IH[r][k] * x[k];
        gi[r] = a;
        float b = GRU_B_HH[r];
        for (int k = 0; k < GRU_H; k++) b += GRU_W_HH[r][k] * s->h[k];
        gh[r] = b;
    }

    float hn[GRU_H];
    for (int j = 0; j < GRU_H; j++) {
        float rg = sigmoidf_(gi[j] + gh[j]);
        float zg = sigmoidf_(gi[GRU_H + j] + gh[GRU_H + j]);
        float ng = tanhf(gi[2 * GRU_H + j] + rg * gh[2 * GRU_H + j]);
        hn[j] = (1.f - zg) * ng + zg * s->h[j];
    }
    memcpy(s->h, hn, sizeof hn);

    float y = GRU_FC_B;
    for (int j = 0; j < GRU_H; j++) y += GRU_FC_W[j] * s->h[j];
    return sigmoidf_(y);
}
