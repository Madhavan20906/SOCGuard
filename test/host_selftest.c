/* host_selftest.c - runs on the development host (gcc or qcc).
 * 1. Proves the C GRU matches PyTorch on the exported reference vectors.
 * 2. Reports GRU and EKF accuracy and per-step compute time on a CSV. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../src/gru.h"
#include "../src/ekf.h"
#include "../model/gru_testvec.h"

static double now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e9 + ts.tv_nsec;
}

int main(int argc, char **argv)
{
    gru_state_t s;
    gru_reset(&s);
    float maxerr = 0.f;
    for (int k = 0; k < TV_N; k++) {
        float y = gru_step(&s, TV_X[k]);
        float e = fabsf(y - TV_Y[k]);
        if (e > maxerr) maxerr = e;
    }
    printf("[1] C GRU vs PyTorch over %d steps: max |err| = %.2e  -> %s\n",
           TV_N, maxerr, maxerr < 1e-4f ? "PASS" : "FAIL");
    if (maxerr >= 1e-4f) return 1;

    if (argc < 2) return 0;
    FILE *f = fopen(argv[1], "r");
    if (!f) { perror(argv[1]); return 1; }
    char line[256];
    if (!fgets(line, sizeof line, f)) return 1;
    ekf_t ekf;
    ekf_init(&ekf, 2.0f, 0.05f);
    gru_reset(&s);
    double se_g = 0, se_e = 0, t_g = 0, t_e = 0, worst_g = 0;
    long n = 0, nb = 0;
    float t, v, i, temp, ref;
    int ep;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%f,%f,%f,%f,%f,%d", &t, &v, &i, &temp, &ref, &ep) < 5) continue;
        float x[3] = {v, i, temp};
        double a = now_ns();
        float g = gru_step(&s, x);
        double b = now_ns();
        float e = ekf_step(&ekf, t, v, i);
        double c = now_ns();
        t_g += b - a; t_e += c - b;
        if (b - a > worst_g) worst_g = b - a;
        if (n++ >= 100) { se_g += (g - ref) * (g - ref); se_e += (e - ref) * (e - ref); nb++; }
    }
    fclose(f);
    printf("[2] %ld samples  GRU RMSE %.2f%%  EKF RMSE %.2f%%\n", n,
           100 * sqrt(se_g / nb), 100 * sqrt(se_e / nb));
    printf("[3] compute/step  GRU mean %.0f ns (worst %.0f ns)  EKF mean %.0f ns\n",
           t_g / n, worst_g, t_e / n);
    return 0;
}
