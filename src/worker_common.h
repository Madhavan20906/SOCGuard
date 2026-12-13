#ifndef SOCGUARD_WORKER_COMMON_H
#define SOCGUARD_WORKER_COMMON_H
#include "../include/bms_proto.h"

int worker_main(int argc, char **argv, int role, const char *name,
                void (*init)(void), float (*step)(const bms_sample_t *));
#endif
