/*
 * bms_proto.h - shared message protocol for SOCGuard.
 *
 * Topology (all QNX native IPC):
 *
 *   bms_sensor  : resource manager at /dev/bms/cell0 (devctl + read)
 *   bms_supervisor : server channel registered with name_attach("bms_supervisor")
 *   soc_gru / soc_ekf : worker clients; they MsgSend() a result and stay
 *                       REPLY-blocked until the supervisor replies with the
 *                       next sample ("reply-driven worker" pattern).
 *
 * The supervisor never blocks on a worker, so a crashed or hung model can
 * never stall the control loop.
 */
#ifndef BMS_PROTO_H
#define BMS_PROTO_H

#include <stdint.h>

#define BMS_SENSOR_PATH      "/dev/bms/cell0"
#define BMS_SUPERVISOR_NAME  "bms_supervisor"

/* One battery sample. current > 0 means discharge. */
typedef struct {
    uint32_t seq;      /* monotonically increasing sample number   */
    float    t;        /* dataset time stamp [s]                     */
    float    v;        /* terminal voltage [V]                       */
    float    i;        /* current [A], + = discharge                 */
    float    temp;     /* cell temperature [degC]                    */
    float    soc_ref;  /* reference SOC from dataset (for plotting)  */
} bms_sample_t;

#ifdef __QNX__
#include <sys/iomsg.h>
#include <devctl.h>

/* Binary sample fetch from the sensor resource manager. */
#define DCMD_BMS_GET_SAMPLE  __DIOF(_DCMD_MISC, 0x42, bms_sample_t)

/* Private message types live above the I/O message range. */
#define BMS_MSG_BASE   (_IO_MAX + 0x100)
#define BMS_MSG_HELLO  (BMS_MSG_BASE + 1)   /* worker is up, give me work    */
#define BMS_MSG_RESULT (BMS_MSG_BASE + 2)   /* result for seq, give me more  */
#endif

enum { BMS_ROLE_GRU = 0, BMS_ROLE_EKF = 1, BMS_NROLES = 2 };

/* Worker -> supervisor. Reply payload is a bms_sample_t. */
typedef struct {
    uint16_t type;
    uint16_t subtype;
    int32_t  role;
    uint32_t seq;         /* seq of the sample this result belongs to */
    float    soc;         /* estimate in [0,1]                         */
    uint32_t compute_ns;  /* time spent inside the estimator           */
} bms_worker_msg_t;

#endif
