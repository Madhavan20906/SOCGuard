/* soc_ekf.c - fallback estimator: 2-state EKF (see ekf.c). Usage: soc_ekf [-p prio] */
#include "ekf.h"
#include "worker_common.h"

static ekf_t g_ekf;

static void init(void) { ekf_init(&g_ekf, 2.0f, 0.05f); }

static float step(const bms_sample_t *s) { return ekf_step(&g_ekf, s->t, s->v, s->i); }

int main(int argc, char **argv)
{
    return worker_main(argc, argv, BMS_ROLE_EKF, "soc_ekf", init, step);
}
