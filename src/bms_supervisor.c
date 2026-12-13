/*
 * bms_supervisor.c - SOCGuard real-time supervisor.
 *
 * Runs a fixed-period control loop (default 100 Hz) driven by a kernel timer
 * pulse. Each tick it:
 *   1. grades the results of the previous tick: a worker that has not replied
 *      within one period has MISSED its deadline;
 *   2. selects the output: GRU if fresh, warmed up and sane, else the EKF,
 *      else hold the last value (fail-operational, never fail-silent);
 *   3. reads a sample from /dev/bms/cell0 (devctl -> resource manager);
 *   4. dispatches it by MsgReply()-ing to every idle worker.
 *
 * QNX mechanisms used:
 *   - name_attach() channel with disconnect/unblock pulses: the kernel tells
 *     us the instant a worker process dies, no polling or heartbeats;
 *   - reply-driven workers: the supervisor only Receives and Replies, so it
 *     never blocks on a model, however slow or broken that model is;
 *   - timer_create() + SIGEV_PULSE: periodic tick delivered as a message;
 *   - SCHED_FIFO priorities + priority inheritance through message passing;
 *   - ClockCycles() for nanosecond-resolution latency measurement;
 *   - watchdog: N consecutive misses -> SIGKILL -> kernel pulse -> respawn.
 *
 * usage: bms_supervisor [-p prio] [-w worker_prio] [-t telem_prio]
 *                       [-P period_us] [-H hang_ticks] [-W warmup_steps]
 *                       [-u host:port] [-d bindir] [-n] [-s stats_secs]
 */
#include <arpa/inet.h>
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/socket.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>
#include "../include/bms_proto.h"

extern char **environ;

#define PULSE_TICK  (_PULSE_CODE_MINAVAIL + 1)
#define HIST_US     50000                 /* histogram range: 0..50 ms in 1 us bins */
#define RING        2048

enum { SRC_GRU = 0, SRC_EKF = 1, SRC_HOLD = 2 };
static const char *SRC_NAME[] = { "GRU", "EKF", "HOLD" };

typedef struct {
    const char *name;
    char bin[256];
    pid_t pid;
    int scoid;
    int pending_rcvid;        /* worker REPLY-blocked waiting for work, or -1 */
    int awaiting;             /* sample dispatched, result not yet back       */
    int alive;
    uint32_t sent_seq, last_seq, warm, consec_miss;
    float last_soc;
    uint64_t sent_cyc;
    uint32_t misses, restarts, results, late, kills;
    uint32_t last_lat_ns;
    uint32_t hist[HIST_US + 1];
} worker_t;

typedef struct {
    uint32_t seq;
    float ref, gru, ekf, fused;
    uint8_t src, gru_ok, ekf_ok;
    uint32_t lat_gru_ns, lat_ekf_ns, jit_ns;
    uint32_t miss_gru, miss_ekf, rst_gru, rst_ekf;
} telem_t;

/* ---------- configuration ---------- */
static int cfg_prio = 40, cfg_wprio = 35, cfg_tprio = 20;
static uint32_t cfg_period_us = 10000, cfg_hang = 20, cfg_warmup = 100, cfg_stats_s = 5;
static int cfg_spawn = 1;
static char cfg_host[64];
static int cfg_port = 5005;
static char cfg_bindir[200] = ".";

/* ---------- state ---------- */
static worker_t W[BMS_NROLES];
static uint64_t g_cps, g_period_cyc, g_prev_tick;
static uint32_t g_tick_hist[HIST_US + 1], g_jit_max_ns, g_ticks;
static uint32_t g_jit_win, g_jit_win_out;   /* 1-second windowed max for the dashboard */
static bms_sample_t g_prev_sample;
static int g_have_prev, g_src = -1, g_sensor_fd = -1;
static float g_fused = 0.5f;
static volatile sig_atomic_t g_quit;

static telem_t g_ring[RING];
static _Atomic uint32_t g_head, g_tail;

/* ---------- helpers ---------- */
static inline uint32_t cyc2ns(uint64_t c) { return (uint32_t)(c * 1000000000ull / g_cps); }

static inline void hist_add(uint32_t *h, uint32_t ns)
{
    uint32_t us = ns / 1000;
    h[us > HIST_US ? HIST_US : us]++;
}

static uint32_t hist_pct(const uint32_t *h, double p)
{
    uint64_t n = 0, acc = 0;
    for (int k = 0; k <= HIST_US; k++) n += h[k];
    if (!n) return 0;
    uint64_t target = (uint64_t)(p * (double)n);
    for (int k = 0; k <= HIST_US; k++) { acc += h[k]; if (acc > target) return (uint32_t)k; }
    return HIST_US;
}

static uint32_t hist_max(const uint32_t *h)
{
    for (int k = HIST_US; k >= 0; k--) if (h[k]) return (uint32_t)k;
    return 0;
}

static void set_prio(int prio)
{
    struct sched_param sp = { .sched_priority = prio };
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
}

static void spawn_worker(worker_t *w)
{
    if (!cfg_spawn || g_quit) return;
    char prio[16];
    snprintf(prio, sizeof prio, "%d", cfg_wprio);
    char *argv[] = { w->bin, "-p", prio, NULL };
    pid_t pid;
    int rc = posix_spawn(&pid, w->bin, NULL, NULL, argv, environ);
    if (rc != EOK) {
        fprintf(stderr, "[supervisor] spawn %s failed: %s\n", w->bin, strerror(rc));
        return;
    }
    w->pid = pid;
    printf("[supervisor] spawned %s pid %d\n", w->name, pid);
}

static void push_telem(const telem_t *t)
{
    uint32_t h = atomic_load_explicit(&g_head, memory_order_relaxed);
    uint32_t n = (h + 1) % RING;
    if (n == atomic_load_explicit(&g_tail, memory_order_acquire)) return; /* full: drop */
    g_ring[h] = *t;
    atomic_store_explicit(&g_head, n, memory_order_release);
}

static void open_sensor(void)
{
    if (g_sensor_fd != -1) close(g_sensor_fd);
    g_sensor_fd = open(BMS_SENSOR_PATH, O_RDONLY);
}

/* ---------- the control-loop tick ---------- */
static void on_tick(void)
{
    uint64_t now = ClockCycles();
    if (g_prev_tick) {
        int64_t d = (int64_t)(now - g_prev_tick) - (int64_t)g_period_cyc;
        uint32_t jit = cyc2ns((uint64_t)(d < 0 ? -d : d));
        hist_add(g_tick_hist, jit);
        if (jit > g_jit_max_ns) g_jit_max_ns = jit;
        if (jit > g_jit_win) g_jit_win = jit;
    }
    if (g_ticks % (1000000u / cfg_period_us) == 0) { g_jit_win_out = g_jit_win; g_jit_win = 0; }
    g_prev_tick = now;
    g_ticks++;

    /* 1. grade the previous tick */
    int fresh[BMS_NROLES] = {0};
    for (int r = 0; r < BMS_NROLES; r++) {
        worker_t *w = &W[r];
        if (w->awaiting) {
            w->misses++;
            if (++w->consec_miss == cfg_hang && w->pid > 0) {
                printf("[supervisor] WATCHDOG: %s missed %u deadlines in a row -> SIGKILL pid %d\n",
                       w->name, cfg_hang, w->pid);
                kill(w->pid, SIGKILL);
                w->kills++;
            }
        }
        fresh[r] = g_have_prev && w->alive && !w->awaiting && w->last_seq == g_prev_sample.seq;
    }

    /* 2. select the output (simplex arbitration) */
    worker_t *g = &W[BMS_ROLE_GRU], *e = &W[BMS_ROLE_EKF];
    int gru_ok = fresh[BMS_ROLE_GRU] && g->warm >= cfg_warmup &&
                 g->last_soc >= 0.f && g->last_soc <= 1.f;
    int ekf_ok = fresh[BMS_ROLE_EKF];
    int src = gru_ok ? SRC_GRU : (ekf_ok ? SRC_EKF : SRC_HOLD);
    if (src == SRC_GRU) g_fused = g->last_soc;
    else if (src == SRC_EKF) g_fused = e->last_soc;
    if (g_have_prev && src != g_src) {
        const char *why = gru_ok ? "GRU healthy"
                        : !g->alive ? "GRU process down"
                        : g->awaiting ? "GRU missed deadline"
                        : g->warm < cfg_warmup ? "GRU warming up" : "GRU stale";
        printf("[supervisor] SOURCE %s -> %s (%s)\n",
               g_src < 0 ? "-" : SRC_NAME[g_src], SRC_NAME[src], why);
        g_src = src;
    }
    if (g_have_prev) {
        telem_t t = {
            .seq = g_prev_sample.seq, .ref = g_prev_sample.soc_ref,
            .gru = g->last_soc, .ekf = e->last_soc, .fused = g_fused,
            .src = (uint8_t)src, .gru_ok = (uint8_t)gru_ok, .ekf_ok = (uint8_t)ekf_ok,
            .lat_gru_ns = g->last_lat_ns, .lat_ekf_ns = e->last_lat_ns,
            .jit_ns = g_jit_win_out,
            .miss_gru = g->misses, .miss_ekf = e->misses,
            .rst_gru = g->restarts, .rst_ekf = e->restarts,
        };
        push_telem(&t);
    }

    /* 3. acquire a sample through the resource manager */
    bms_sample_t s;
    if (g_sensor_fd == -1) open_sensor();
    if (g_sensor_fd == -1 ||
        devctl(g_sensor_fd, DCMD_BMS_GET_SAMPLE, &s, sizeof s, NULL) != EOK) {
        open_sensor();
        g_have_prev = 0;
        return;
    }

    /* 4. dispatch to idle workers: a non-blocking MsgReply */
    for (int r = 0; r < BMS_NROLES; r++) {
        worker_t *w = &W[r];
        if (w->pending_rcvid == -1) continue;
        w->sent_cyc = ClockCycles();
        if (MsgReply(w->pending_rcvid, EOK, &s, sizeof s) == -1) {
            w->pending_rcvid = -1;
            continue;
        }
        w->pending_rcvid = -1;
        w->awaiting = 1;
        w->sent_seq = s.seq;
    }
    g_prev_sample = s;
    g_have_prev = 1;
}

/* ---------- message handlers ---------- */
static void on_worker_msg(int rcvid, const bms_worker_msg_t *m, const struct _msg_info *info)
{
    if (m->role < 0 || m->role >= BMS_NROLES) { MsgError(rcvid, EINVAL); return; }
    worker_t *w = &W[m->role];
    uint64_t now = ClockCycles();

    if (m->type == BMS_MSG_HELLO) {
        w->pid = info->pid;
        w->scoid = info->scoid;
        w->alive = 1;
        w->awaiting = 0;
        w->warm = 0;
        w->consec_miss = 0;
        printf("[supervisor] %s online (pid %d)%s\n", w->name, info->pid,
               m->role == BMS_ROLE_GRU ? ", warming up" : "");
    } else {
        if (w->awaiting && m->seq == w->sent_seq) {
            uint32_t lat = cyc2ns(now - w->sent_cyc);
            hist_add(w->hist, lat);
            w->last_lat_ns = lat;
            if (lat > cfg_period_us * 1000u) w->late++;
            w->awaiting = 0;
        }
        w->last_seq = m->seq;
        w->last_soc = m->soc;
        w->results++;
        w->warm++;
        w->consec_miss = 0;
        if (m->role == BMS_ROLE_GRU && w->warm == cfg_warmup)
            printf("[supervisor] %s warm-up complete\n", w->name);
    }
    w->pending_rcvid = rcvid;   /* hold the reply: this is the next work slot */
}

static void on_pulse(const struct _pulse *p)
{
    switch (p->code) {
    case PULSE_TICK:
        on_tick();
        break;
    case _PULSE_CODE_DISCONNECT:
        for (int r = 0; r < BMS_NROLES; r++) {
            worker_t *w = &W[r];
            if (w->scoid != p->scoid) continue;
            printf("[supervisor] KERNEL: %s (pid %d) connection lost -> process gone, respawning\n",
                   w->name, w->pid);
            w->alive = 0;
            w->awaiting = 0;
            w->pending_rcvid = -1;
            w->scoid = -1;
            w->pid = -1;
            w->restarts++;
            spawn_worker(w);
        }
        ConnectDetach(p->scoid);
        break;
    case _PULSE_CODE_UNBLOCK:
        for (int r = 0; r < BMS_NROLES; r++)
            if (W[r].pending_rcvid == p->value.sival_int) W[r].pending_rcvid = -1;
        MsgError(p->value.sival_int, EINTR);
        break;
    default:
        break;
    }
}

/* ---------- telemetry + stats thread (low priority, off the RT path) ---------- */
static void print_stats(void)
{
    printf("---- stats: %u ticks, period %u us, tick jitter p99 %u us max %u us\n",
           g_ticks, cfg_period_us, hist_pct(g_tick_hist, 0.99), g_jit_max_ns / 1000);
    for (int r = 0; r < BMS_NROLES; r++) {
        worker_t *w = &W[r];
        printf("     %-8s lat p50 %4u us  p99 %5u us  max %5u us | misses %u late %u "
               "restarts %u watchdog-kills %u\n",
               w->name, hist_pct(w->hist, 0.5), hist_pct(w->hist, 0.99), hist_max(w->hist),
               w->misses, w->late, w->restarts, w->kills);
    }
    fflush(stdout);
}

static void *telem_thread(void *arg)
{
    (void)arg;
    set_prio(cfg_tprio);
    int sock = -1;
    struct sockaddr_in dst;
    if (cfg_host[0]) {
        sock = socket(AF_INET, SOCK_DGRAM, 0);
        memset(&dst, 0, sizeof dst);
        dst.sin_family = AF_INET;
        dst.sin_port = htons((uint16_t)cfg_port);
        inet_pton(AF_INET, cfg_host, &dst.sin_addr);
        fcntl(sock, F_SETFL, O_NONBLOCK);
    }
    struct timespec nap = { 0, 20000000 };      /* 20 ms */
    uint32_t loops = 0;
    char buf[512];
    while (!g_quit) {
        nanosleep(&nap, NULL);
        uint32_t t = atomic_load_explicit(&g_tail, memory_order_relaxed);
        uint32_t h = atomic_load_explicit(&g_head, memory_order_acquire);
        while (t != h) {
            const telem_t *x = &g_ring[t];
            if (sock != -1 && (x->seq % 2 == 0)) {    /* 50 Hz to the dashboard */
                int n = snprintf(buf, sizeof buf,
                    "{\"seq\":%u,\"ref\":%.4f,\"gru\":%.4f,\"ekf\":%.4f,\"fused\":%.4f,"
                    "\"src\":\"%s\",\"gru_ok\":%u,\"ekf_ok\":%u,\"lat_gru_us\":%.1f,"
                    "\"lat_ekf_us\":%.1f,\"jit_max_us\":%.1f,\"miss_gru\":%u,\"miss_ekf\":%u,"
                    "\"rst_gru\":%u,\"rst_ekf\":%u}\n",
                    x->seq, x->ref, x->gru, x->ekf, x->fused, SRC_NAME[x->src],
                    x->gru_ok, x->ekf_ok, x->lat_gru_ns / 1e3, x->lat_ekf_ns / 1e3,
                    x->jit_ns / 1e3, x->miss_gru, x->miss_ekf, x->rst_gru, x->rst_ekf);
                sendto(sock, buf, (size_t)n, 0, (struct sockaddr *)&dst, sizeof dst);
            }
            t = (t + 1) % RING;
        }
        atomic_store_explicit(&g_tail, t, memory_order_release);
        if (++loops % (cfg_stats_s * 50) == 0) print_stats();
    }
    return NULL;
}

static void on_sigint(int sig) { (void)sig; g_quit = 1; }

int main(int argc, char **argv)
{
    int opt;
    snprintf(cfg_bindir, sizeof cfg_bindir, "%s", dirname(strdup(argv[0])));
    while ((opt = getopt(argc, argv, "p:w:t:P:H:W:u:d:ns:")) != -1) {
        switch (opt) {
        case 'p': cfg_prio = atoi(optarg); break;
        case 'w': cfg_wprio = atoi(optarg); break;
        case 't': cfg_tprio = atoi(optarg); break;
        case 'P': cfg_period_us = (uint32_t)atoi(optarg); break;
        case 'H': cfg_hang = (uint32_t)atoi(optarg); break;
        case 'W': cfg_warmup = (uint32_t)atoi(optarg); break;
        case 'd': snprintf(cfg_bindir, sizeof cfg_bindir, "%s", optarg); break;
        case 'n': cfg_spawn = 0; break;
        case 's': cfg_stats_s = (uint32_t)atoi(optarg); break;
        case 'u': {
            char *c = strchr(optarg, ':');
            if (c) { *c = 0; cfg_port = atoi(c + 1); }
            snprintf(cfg_host, sizeof cfg_host, "%s", optarg);
            break;
        }
        default:
            fprintf(stderr, "usage: %s [-p prio] [-w worker_prio] [-t telem_prio] [-P period_us]\n"
                            "        [-H hang_ticks] [-W warmup] [-u host:port] [-d bindir] [-n] [-s secs]\n",
                    argv[0]);
            return 1;
        }
    }

    g_cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    g_period_cyc = g_cps / 1000000ull * cfg_period_us;
    for (int r = 0; r < BMS_NROLES; r++) {
        W[r].pending_rcvid = -1;
        W[r].scoid = -1;
        W[r].pid = -1;
    }
    W[BMS_ROLE_GRU].name = "soc_gru";
    W[BMS_ROLE_EKF].name = "soc_ekf";
    snprintf(W[BMS_ROLE_GRU].bin, sizeof W[0].bin, "%s/soc_gru", cfg_bindir);
    snprintf(W[BMS_ROLE_EKF].bin, sizeof W[0].bin, "%s/soc_ekf", cfg_bindir);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    set_prio(cfg_prio);

    name_attach_t *att = name_attach(NULL, BMS_SUPERVISOR_NAME, 0);
    if (!att) { perror("name_attach"); return 1; }

    open_sensor();
    if (g_sensor_fd == -1) fprintf(stderr, "[supervisor] waiting for %s ...\n", BMS_SENSOR_PATH);

    pthread_t tt;
    pthread_create(&tt, NULL, telem_thread, NULL);

    /* periodic tick: kernel timer -> pulse on our own channel */
    int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, cfg_prio, PULSE_TICK, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) { perror("timer_create"); return 1; }
    struct itimerspec its = {
        .it_value    = { 0, (long)cfg_period_us * 1000 },
        .it_interval = { 0, (long)cfg_period_us * 1000 },
    };
    if (cfg_period_us >= 1000000) {
        its.it_value.tv_sec = its.it_interval.tv_sec = cfg_period_us / 1000000;
        its.it_value.tv_nsec = its.it_interval.tv_nsec = (long)(cfg_period_us % 1000000) * 1000;
    }

    for (int r = 0; r < BMS_NROLES; r++) spawn_worker(&W[r]);
    timer_settime(tid, 0, &its, NULL);

    printf("[supervisor] up: period %u us, prio %d, workers prio %d, watchdog %u ticks, warm-up %u\n",
           cfg_period_us, cfg_prio, cfg_wprio, cfg_hang, cfg_warmup);
    fflush(stdout);

    union {
        uint16_t type;
        struct _pulse pulse;
        bms_worker_msg_t w;
        char raw[512];
    } msg;
    struct _msg_info info;

    while (!g_quit) {
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);
        if (rcvid == -1) {
            if (errno == EINTR) continue;
            perror("MsgReceive");
            break;
        }
        if (rcvid == 0) { on_pulse(&msg.pulse); continue; }
        if (msg.type == _IO_CONNECT) { MsgReply(rcvid, EOK, NULL, 0); continue; }  /* name_open */
        if (msg.type > _IO_BASE && msg.type <= _IO_MAX) { MsgError(rcvid, ENOSYS); continue; }
        if (msg.type == BMS_MSG_HELLO || msg.type == BMS_MSG_RESULT) {
            on_worker_msg(rcvid, &msg.w, &info);
            continue;
        }
        MsgError(rcvid, ENOSYS);
    }

    timer_delete(tid);
    for (int r = 0; r < BMS_NROLES; r++) if (W[r].pid > 0) kill(W[r].pid, SIGTERM);
    print_stats();
    name_detach(att, 0);
    return 0;
}
