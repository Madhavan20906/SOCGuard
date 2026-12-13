/*
 * bms_load.c - CPU hog for the real-time demo. Spawns one busy thread per CPU
 * at a chosen priority (SCHED_RR), simulating a heavy infotainment / logging /
 * analytics workload sharing the SoC with the BMS.
 *
 *   on -p 10 ...   or simply:   ./bms_load -p 10 [-t threads] [-d seconds]
 */
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void *burn(void *arg)
{
    (void)arg;
    volatile unsigned long x = 0;
    for (;;) x++;
    return NULL;
}

int main(int argc, char **argv)
{
    int prio = 10, threads = (int)sysconf(_SC_NPROCESSORS_ONLN), secs = 0, opt;
    while ((opt = getopt(argc, argv, "p:t:d:")) != -1) {
        if (opt == 'p') prio = atoi(optarg);
        else if (opt == 't') threads = atoi(optarg);
        else if (opt == 'd') secs = atoi(optarg);
    }
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, SCHED_RR);
    struct sched_param sp = { .sched_priority = prio };
    pthread_attr_setschedparam(&a, &sp);
    for (int k = 0; k < threads; k++) {
        pthread_t t;
        if (pthread_create(&t, &a, burn, NULL) != 0) perror("pthread_create");
    }
    printf("bms_load: %d busy threads at priority %d (SCHED_RR)%s\n", threads, prio,
           secs ? "" : ", Ctrl-C or slay bms_load to stop");
    fflush(stdout);
    if (secs) { sleep((unsigned)secs); return 0; }
    for (;;) pause();
}
