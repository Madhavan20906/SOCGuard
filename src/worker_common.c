/*
 * worker_common.c - reply-driven worker loop shared by soc_gru and soc_ekf.
 *
 * The worker connects to the supervisor with name_open() and then lives in a
 * single MsgSend() loop: it sends its last result and stays REPLY-blocked
 * until the supervisor replies with the next sample. The worker never owns
 * the schedule; the supervisor does.
 *
 * Fault injection for demos:
 *   slay -s SIGUSR1 soc_gru   -> next inference stalls 300 ms (watchdog kills it)
 *   slay -s SIGUSR2 soc_gru   -> next inference stalls  30 ms (transient misses only)
 *   slay soc_gru              -> process dies (kernel notifies the supervisor)
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include "../include/bms_proto.h"
#include "worker_common.h"

static volatile sig_atomic_t g_stall_ms;

static void on_sig(int sig) { g_stall_ms = (sig == SIGUSR1) ? 300 : 30; }

static void spin_ms(int ms)
{
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    uint64_t end = ClockCycles() + cps / 1000 * (uint64_t)ms;
    while (ClockCycles() < end) { /* burn CPU like a runaway model */ }
}

int worker_main(int argc, char **argv, int role, const char *name,
                void (*init)(void), float (*step)(const bms_sample_t *))
{
    int prio = 35, opt;
    while ((opt = getopt(argc, argv, "p:")) != -1)
        if (opt == 'p') prio = atoi(optarg);

    struct sched_param sp = { .sched_priority = prio };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != EOK)
        fprintf(stderr, "%s: could not set priority %d\n", name, prio);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sig;
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);

    int coid = -1;
    for (int tries = 0; coid == -1; tries++) {
        coid = name_open(BMS_SUPERVISOR_NAME, 0);
        if (coid == -1) {
            if (tries == 50) { perror("name_open " BMS_SUPERVISOR_NAME); return 1; }
            usleep(100000);
        }
    }

    init();
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    bms_worker_msg_t msg = { .type = BMS_MSG_HELLO, .role = role };
    bms_sample_t s;

    printf("%s: pid %d connected, prio %d\n", name, getpid(), prio);
    fflush(stdout);

    for (;;) {
        if (MsgSend(coid, &msg, sizeof msg, &s, sizeof s) == -1) {
            if (errno == EINTR) continue;          /* signal while blocked: resend */
            perror("MsgSend");
            return 1;
        }
        uint64_t c0 = ClockCycles();
        if (g_stall_ms) { int ms = g_stall_ms; g_stall_ms = 0; spin_ms(ms); }
        float soc = step(&s);
        uint64_t c1 = ClockCycles();

        msg.type = BMS_MSG_RESULT;
        msg.seq = s.seq;
        msg.soc = soc;
        msg.compute_ns = (uint32_t)((c1 - c0) * 1000000000ull / cps);
    }
}
