/* soc_gru.c - primary estimator: streaming GRU (see gru.c). Usage: soc_gru [-p prio] */
#include "gru.h"
#include "worker_common.h"

static gru_state_t g_state;

static void init(void) { gru_reset(&g_state); }

static float step(const bms_sample_t *s)
{
    const float x[GRU_IN] = { s->v, s->i, s->temp };
    return gru_step(&g_state, x);
}

int main(int argc, char **argv)
{
    return worker_main(argc, argv, BMS_ROLE_GRU, "soc_gru", init, step);
}
