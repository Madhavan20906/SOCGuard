#include <math.h>
#include "ekf.h"
#include "ocv.h"

void ekf_init(ekf_t *e, float capacity_ah, float r0)
{
    e->q_ah = capacity_ah;
    e->r0 = r0;
    e->r1 = 0.03f;
    e->c1 = 1000.f;
    e->q_soc = 1e-8f;
    e->q_v1 = 1e-6f;
    e->r_v = 1e-4f;
    e->init = 0;
}

static void reinit(ekf_t *e, float t, float v, float i)
{
    e->soc = ocv_inverse(v + i * e->r0);
    e->v1 = 0.f;
    e->P[0][0] = 0.02f; e->P[0][1] = 0.f;
    e->P[1][0] = 0.f;   e->P[1][1] = 0.01f;
    e->last_t = t;
    e->init = 1;
}

float ekf_step(ekf_t *e, float t, float v, float i)
{
    float dt = t - e->last_t;

    /* First sample, or the replayed dataset wrapped: re-initialise from voltage. */
    if (!e->init || dt < 0.f || dt > 600.f) {
        reinit(e, t, v, i);
        return e->soc;
    }
    e->last_t = t;

    /* ---- predict ---- */
    float a = expf(-dt / (e->r1 * e->c1));
    e->soc -= i * dt / (3600.f * e->q_ah);
    e->v1 = a * e->v1 + (1.f - a) * e->r1 * i;
    /* P = F P F' + Q, F = diag(1, a) */
    e->P[0][0] += e->q_soc * dt;
    e->P[0][1] *= a;
    e->P[1][0] *= a;
    e->P[1][1] = a * a * e->P[1][1] + e->q_v1 * dt;

    /* ---- update ---- */
    float docv;
    float v_pred = ocv_eval(e->soc, &docv) - i * e->r0 - e->v1;
    float H0 = docv, H1 = -1.f;
    float PH0 = e->P[0][0] * H0 + e->P[0][1] * H1;
    float PH1 = e->P[1][0] * H0 + e->P[1][1] * H1;
    float S = H0 * PH0 + H1 * PH1 + e->r_v;
    float K0 = PH0 / S, K1 = PH1 / S;
    float y = v - v_pred;
    e->soc += K0 * y;
    e->v1 += K1 * y;
    /* P = (I - K H) P */
    float p00 = e->P[0][0] - K0 * (H0 * e->P[0][0] + H1 * e->P[1][0]);
    float p01 = e->P[0][1] - K0 * (H0 * e->P[0][1] + H1 * e->P[1][1]);
    float p10 = e->P[1][0] - K1 * (H0 * e->P[0][0] + H1 * e->P[1][0]);
    float p11 = e->P[1][1] - K1 * (H0 * e->P[0][1] + H1 * e->P[1][1]);
    e->P[0][0] = p00; e->P[0][1] = p01; e->P[1][0] = p10; e->P[1][1] = p11;

    e->soc = ocv_clamp01(e->soc);
    return e->soc;
}
