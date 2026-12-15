# Devpost submission: SOCGuard

> Paste each section into the matching Devpost field. Replace every **[FILL]** with your measured numbers.
> Read it once and change anything that doesn't sound like you. Judges value your own voice.

**Category:** Automotive & Mobility
**Bonus prize:** Best Use of QNX-specific Technologies
**Repo:** https://github.com/Madhavan20906/SOCGuard
**Video:** https://youtu.be/ywLX0Q7WM6M

---

## Tagline (one line)
ML battery state-of-charge estimation that can crash, hang or lie, and the vehicle never notices: a simplex safety architecture built from QNX microkernel primitives.

## Inspiration
Neural networks estimate an EV battery's state of charge (SOC) better than classical filters on real, ageing cells, but almost no production BMS ships one. A neural network gives no timing guarantee and no defined behaviour when it fails, and a BMS that goes silent can strand a vehicle or damage a pack. I had already built a GRU SOC estimator for microcontrollers. I wanted to know what it would take to make one *safe* to deploy, and QNX's microkernel turned out to give most of the answer for free.

## What it does
SOCGuard runs a **GRU neural network as the primary SOC estimator** and a **2-state Extended Kalman Filter as a guaranteed fallback**, each in its own QNX process. A **real-time supervisor** running at 100 Hz:
- grades every inference against a hard **10 ms deadline**;
- switches the output to the EKF **within one control period** if the GRU misses a deadline, crashes or hangs;
- detects a crashed model instantly through a **kernel disconnect pulse** (no heartbeats, no polling);
- kills a hung model with a **watchdog** after 20 missed deadlines and **respawns** it;
- keeps the EKF in charge during the GRU's 100-step **warm-up** and readmits it automatically.

The output never stops. Battery data comes from a **resource manager at `/dev/bms/cell0`** (`cat` it, or read it with a custom `devctl()`).

A **live browser dashboard** shows the output SOC, which estimator is in charge (a 10 ms-resolution ribbon with fault events pinned on the chart), GRU response time and loop jitter against the 10 ms deadline, and a plain-language log of what the supervisor did.

Demo scenarios (all live in the video): model crash, model hang, transient stall, CPU overload with real-time priorities, and CPU overload with naive priorities.

## How I built it
- **bms_sensor**: QNX resource manager (`resmgr_attach`, `iofunc_*`, custom `__DIOF` devctl) replaying a cell dataset at 100 Hz from `CLOCK_MONOTONIC`.
- **bms_supervisor**: a `name_attach()` server. `timer_create()` + `SIGEV_PULSE` delivers the tick as a message. **Reply-driven workers**: each model `MsgSend()`s its result and stays REPLY-blocked, and the supervisor hands out the next sample with a non-blocking `MsgReply()`. Because the supervisor only Receives and Replies, a broken model can never block the control loop. `_PULSE_CODE_DISCONNECT` gives crash detection; `posix_spawn` + `SIGKILL` give restart.
- **soc_gru / soc_ekf**: the GRU was trained in PyTorch and exported to **plain C99** (no runtime, no heap, fixed work per step). `make hosttest` proves the C port matches PyTorch to **1.2e-7**.
- **Timing**: `ClockCycles()` + syspage `qtime` for nanosecond latency histograms; `SCHED_FIFO` priorities (supervisor 40 > models 35 > telemetry 20 > load 10) with priority inheritance through message passing.
- **Dashboard**: a zero-dependency browser UI (Python stdlib server + Server-Sent Events + canvas), fed over UDP by a lock-free ring and a low-priority telemetry thread, so networking never touches the real-time path. Record and replay built in.

## Results (QNX 8.0, VMware x86_64)
| Condition | GRU latency p99 / max | Tick jitter p99 / max | Deadline misses |
|---|---|---|---|
| Idle | 112 / 641 µs | 1.8 / 10.9 ms | 0 / 1,065 ticks |
| CPU hog on all cores, RT priorities | 39 / 1,433 µs | 4.1 / 320 ms* | 2 / 3,686 ticks (0.05 %)* |
| CPU hog, naive priorities | 15,047 / 20,516 µs | 5.3 / 7.0 ms | 123 / 1,033 ticks (11.9 %) |

Same code, same load: real-time priorities keep the GRU median at 11 µs; naive priorities push it to 3 ms and miss one deadline in eight.

*Measured in a VMware VM on a Windows laptop. VMware occasionally pauses the whole guest (the 320 ms tick); both misses under RT load are of that kind, and the supervisor held its last output for that one tick.

Crash → fallback: within one 10 ms control period (kernel disconnect pulse). Crash → GRU readmitted: ≈ 1 s (100-step warm-up), with no tick left without an output. SOC accuracy: GRU 0.26 % RMSE, EKF 0.24 % RMSE (streaming).

## Challenges
- **Making sure a hung model can't block the loop.** My first design had the supervisor `MsgSend()` to each model with a timeout. But on a channel with unblock pulses, a REPLY-blocked client is only released when the server replies, so a hung server would block the supervisor. Inverting the relationship (models are clients, the supervisor never sends) removed the problem by design.
- **Warm-up after restart.** A restarted GRU has a zero hidden state and is wrong for its first ~100 steps, so the supervisor counts warm-up steps before trusting it again.
- **Honesty about the data.** On simulated data the EKF is as accurate as the GRU, because both share the circuit model. The contribution is the safety architecture, not "ML beats Kalman".

## Accomplishments
- A model crash is invisible at the output.
- Fault detection comes from the kernel, not from application heartbeats.
- A bit-exact C port of the network, verified against PyTorch.

## What I learned
How much of a safety mechanism QNX gives you as primitives: separate address spaces, disconnect pulses, priority inheritance, deterministic scheduling. Also that *who blocks on whom* is the most important design decision in a message-passing system.

## What's next
Train on the NASA PCoE cell data (converter included), replace the replay sensor with an AFE driver on a Raspberry Pi 5, add adaptive-partitioning budgets for the ML process, and add a third diverse estimator for 2-out-of-3 voting.

## Evidence of QNX use (for reviewers)
| QNX feature | File / function |
|---|---|
| Resource manager + custom devctl | `src/bms_sensor.c`: `io_read`, `io_devctl`, `main` |
| Message passing, `name_attach`/`name_open` | `src/bms_supervisor.c`: `main`, `on_worker_msg`, `on_tick`; `src/worker_common.c` |
| Disconnect/unblock pulses | `src/bms_supervisor.c`: `on_pulse` |
| `timer_create` + `SIGEV_PULSE` | `src/bms_supervisor.c`: `main` |
| `ClockCycles()`, syspage qtime | `src/bms_supervisor.c`: `cyc2ns`; `src/worker_common.c` |
| SCHED_FIFO + priority inheritance | `set_prio`, `worker_main` |
| Build | `Makefile` (`qcc -Vgcc_ntox86_64`) |

## Built with
c, qnx, qnx-neutrino, python, pytorch, matplotlib, vmware

## Build and run
QNX SDP 8.0 · target: VMware x86_64 · toolchain: qcc (gcc_ntox86_64). See the README "Build and run" section.

## Project history
Created during the submission period (Nov 2 – Dec 15, 2026). It builds on the idea of my earlier ESP32 SOC research, but the model, C port, QNX architecture and tooling were all written for this hackathon.
