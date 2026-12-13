/* ocv.h - generic Li-ion open-circuit-voltage curve shared by the EKF and
 * the synthetic data generator (tools/make_synthetic.py mirrors this table). */
#ifndef OCV_H
#define OCV_H

#define OCV_N 11
static const float OCV_TABLE[OCV_N] = {
    3.00f, 3.45f, 3.55f, 3.62f, 3.68f, 3.74f, 3.81f, 3.90f, 3.98f, 4.07f, 4.18f
};

static inline float ocv_clamp01(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }

/* OCV(soc) by linear interpolation; slope returned through *docv if non-NULL. */
static inline float ocv_eval(float soc, float *docv)
{
    soc = ocv_clamp01(soc);
    float pos = soc * (OCV_N - 1);
    int k = (int)pos;
    if (k >= OCV_N - 1) k = OCV_N - 2;
    float f = pos - (float)k;
    float slope = (OCV_TABLE[k + 1] - OCV_TABLE[k]) * (OCV_N - 1);
    if (docv) *docv = slope;
    return OCV_TABLE[k] + f * (OCV_TABLE[k + 1] - OCV_TABLE[k]);
}

/* Inverse OCV (used to initialise from a resting voltage). */
static inline float ocv_inverse(float v)
{
    if (v <= OCV_TABLE[0]) return 0.f;
    if (v >= OCV_TABLE[OCV_N - 1]) return 1.f;
    for (int k = 0; k < OCV_N - 1; k++) {
        if (v <= OCV_TABLE[k + 1]) {
            float f = (v - OCV_TABLE[k]) / (OCV_TABLE[k + 1] - OCV_TABLE[k]);
            return ((float)k + f) / (OCV_N - 1);
        }
    }
    return 1.f;
}
#endif
