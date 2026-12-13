/* ekf.h - 2-state extended Kalman filter SOC estimator (the safety fallback).
 * State x = [SOC, v1] with a first-order Thevenin model:
 *   SOC' = SOC - I*dt/(3600*Q)
 *   v1'  = a*v1 + (1-a)*R1*I,  a = exp(-dt/(R1*C1))
 *   V    = OCV(SOC) - I*R0 - v1
 * Deterministic, fixed cost, no allocation: the "simplex" safe estimator. */
#ifndef SOCGUARD_EKF_H
#define SOCGUARD_EKF_H

typedef struct {
    float soc, v1;
    float P[2][2];
    float q_ah, r0, r1, c1;
    float q_soc, q_v1, r_v;
    float last_t;
    int   init;
} ekf_t;

void  ekf_init(ekf_t *e, float capacity_ah, float r0);
float ekf_step(ekf_t *e, float t, float v, float i);

#endif
