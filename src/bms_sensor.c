/*
 * bms_sensor.c - QNX resource manager that publishes a battery cell at
 * /dev/bms/cell0.
 *
 * Replays a CSV (t,v,i,temp,soc_ref[,episode]) one row per period, driven by
 * CLOCK_MONOTONIC so the replay rate is independent of who reads it. In a
 * real BMS this process would sample an ADC/AFE; every client stays unchanged.
 *
 *   devctl(fd, DCMD_BMS_GET_SAMPLE, &s, sizeof s, NULL)   binary, used by supervisor
 *   cat /dev/bms/cell0                                    human-readable, for demos
 *
 * The resource manager runs at the priority of the client that messages it
 * (QNX priority inheritance), so a high-priority supervisor read is never
 * delayed by a low-priority `cat`.
 *
 * usage: bms_sensor -f data/cell_demo.csv [-P period_us] [-p /dev/bms/cell0]
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/resmgr.h>
#include <devctl.h>
#include "../include/bms_proto.h"

static bms_sample_t *g_rows;
static size_t g_nrows;
static uint64_t g_period_ns = 10000000ull;   /* 10 ms -> 100 Hz */
static uint64_t g_t0_ns;

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
static iofunc_attr_t attr;

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void current_sample(bms_sample_t *out)
{
    uint64_t idx = (mono_ns() - g_t0_ns) / g_period_ns;
    *out = g_rows[idx % g_nrows];
    out->seq = (uint32_t)idx;
}

static int load_csv(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); return -1; }
    size_t cap = 4096;
    g_rows = malloc(cap * sizeof *g_rows);
    char line[256];
    if (!fgets(line, sizeof line, f)) { fclose(f); return -1; }   /* header */
    while (fgets(line, sizeof line, f)) {
        bms_sample_t s = {0};
        if (sscanf(line, "%f,%f,%f,%f,%f", &s.t, &s.v, &s.i, &s.temp, &s.soc_ref) < 5) continue;
        if (g_nrows == cap) { cap *= 2; g_rows = realloc(g_rows, cap * sizeof *g_rows); }
        g_rows[g_nrows++] = s;
    }
    fclose(f);
    return g_nrows ? 0 : -1;
}

/* read(): one text line per open(), then EOF, so `cat` works. */
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    if (ocb->offset > 0) {                     /* already delivered: EOF */
        _IO_SET_READ_NBYTES(ctp, 0);
        return _RESMGR_NPARTS(0);
    }
    bms_sample_t s;
    current_sample(&s);
    static char buf[160];
    int n = snprintf(buf, sizeof buf,
                     "seq=%u t=%.1f V=%.4f I=%.3f T=%.2f soc_ref=%.4f\n",
                     s.seq, s.t, s.v, s.i, s.temp, s.soc_ref);
    if ((size_t)n > msg->i.nbytes) n = (int)msg->i.nbytes;
    ocb->offset += n;
    _IO_SET_READ_NBYTES(ctp, n);
    SETIOV(ctp->iov, buf, n);
    return _RESMGR_NPARTS(1);
}

/* devctl(): binary sample for real-time clients. */
static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) return status;

    switch (msg->i.dcmd) {
    case DCMD_BMS_GET_SAMPLE: {
        bms_sample_t *out = _DEVCTL_DATA(msg->o);
        current_sample(out);
        memset(&msg->o, 0, sizeof msg->o);
        msg->o.ret_val = 0;
        msg->o.nbytes = sizeof *out;
        return _RESMGR_PTR(ctp, &msg->o, sizeof msg->o + sizeof *out);
    }
    default:
        return ENOSYS;
    }
}

int main(int argc, char **argv)
{
    const char *csv = "data/cell_demo.csv", *path = BMS_SENSOR_PATH;
    int opt;
    while ((opt = getopt(argc, argv, "f:P:p:")) != -1) {
        switch (opt) {
        case 'f': csv = optarg; break;
        case 'P': g_period_ns = strtoull(optarg, NULL, 0) * 1000ull; break;
        case 'p': path = optarg; break;
        default:
            fprintf(stderr, "usage: %s -f file.csv [-P period_us] [-p path]\n", argv[0]);
            return 1;
        }
    }
    if (load_csv(csv) != 0) { fprintf(stderr, "no samples in %s\n", csv); return 1; }

    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.devctl = io_devctl;
    iofunc_attr_init(&attr, S_IFCHR | 0444, NULL, NULL);

    if (resmgr_attach(dpp, &rattr, path, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) == -1) {
        perror("resmgr_attach (run as root)");
        return 1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    g_t0_ns = mono_ns();
    printf("bms_sensor: %zu samples from %s at %s, %.1f Hz\n",
           g_nrows, csv, path, 1e9 / (double)g_period_ns);
    fflush(stdout);

    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
