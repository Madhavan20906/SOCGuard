# Devpost submission: SOCGuard

> Paste each section into the matching Devpost field.

| Field | Value |
|---|---|
| **Project name** (≤ 60) | SOCGuard: Crash-Proof Neural Battery Estimation on QNX |
| **Elevator pitch** (≤ 200) | A neural battery estimator that can crash, hang or answer late, and the BMS never misses a beat: QNX 8.0 checks it every 10 ms and falls back to a Kalman filter in the same tick. |
| **Category** | Automotive & Mobility |
| **Bonus prize** | Best use of QNX-specific Technologies |
| **Repo** | https://github.com/Madhavan20906/SOCGuard |
| **Video** | https://youtu.be/ywLX0Q7WM6M |
| **Built with** | c, qnx, qnx-sdp-8.0, posix, python, pytorch, numpy, javascript, html5, vmware |
| **QNX version / target / toolchain** | QNX SDP 8.0 · x86_64 VMware VM (`mkqnximage --type=vmware`) · `qcc` 12.2 (`-Vgcc_ntox86_64`) from a Windows 11 host |

---

## About the project (paste everything below into the story field)

## Inspiration
Neural networks estimate a battery's state of charge (SOC) better than classical filters on real, ageing cells, yet production battery management systems (BMS) almost never ship one. The reason isn't accuracy. A neural network gives **no timing guarantee and no defined behaviour when it fails**, and a BMS that goes silent can strand a vehicle or damage a pack.

I had already built a GRU SOC estimator for microcontrollers. For this hackathon I asked a harder question: **what would it take to make one safe to deploy in a car?** QNX's microkernel turned out to answer most of it with primitives that already exist.

## What it does
SOCGuard is a **simplex safety architecture** (an unverified high-performance component guarded by a simple, trusted one) built directly from QNX 8.0 primitives:

- A **GRU neural network** is the primary SOC estimator, and a **2-state Extended Kalman Filter** is the guaranteed fallback. Each runs in **its own QNX process**.
- A **real-time supervisor** runs a 100 Hz loop and grades every answer against a hard **10 ms deadline**:
  - GRU on time and healthy → its estimate drives the output;
  - GRU late, hung or dead → the EKF's estimate is used **in the same tick**;
  - both miss → the output **holds its last value** for that one tick.
- A **crashed** model is reported by the **kernel itself** through a disconnect pulse: no heartbeats, no polling.
- A **hung** model is killed by a watchdog after 20 missed deadlines, **respawned**, warmed up for 100 steps and readmitted automatically.
- Battery data comes from a **QNX resource manager** at `/dev/bms/cell0`: `cat` it, or read binary samples with a custom `devctl()`.
- A **live dashboard** shows the output SOC, which estimator is in charge (a source ribbon with fault events pinned on the chart), GRU response time and loop jitter against the deadline, and a plain-language log of every supervisor decision. Its badge always says whether it shows a **live target**, a **replay** or a **simulation**.

**The output never stops**, whatever the model does.

## Live in the video, from the QNX 8.0 target
1. **Crash:** `slay soc_gru`. The kernel reports the process gone, the EKF covers the same tick, and the GRU is respawned and readmitted.
2. **Hang:** `slay -s SIGUSR1 soc_gru`. The EKF covers each missed tick; after 20 misses the watchdog sends `SIGKILL` and respawns it.
3. **Overload, real-time priorities:** a CPU hog on every core at priority 10. The estimators at 35 and the supervisor at 40 are untouched.
4. **Overload, naive priorities:** the same code with the estimators at the hog's priority. Latency jumps from microseconds to milliseconds and deadline misses pile up.

## How I built it
- **`bms_sensor`**: a QNX resource manager (`resmgr_attach`, `iofunc_*`) with a custom `__DIOF` devctl, replaying a cell dataset at 100 Hz.
- **`bms_supervisor`**: a `name_attach()` server. `timer_create()` + `SIGEV_PULSE` delivers the tick as a message on the same channel as the workers. `_PULSE_CODE_DISCONNECT` gives crash detection; `posix_spawn` + `SIGKILL` give restart.
- **Reply-driven workers (the key design decision):** each model `MsgSend()`s its result and stays REPLY-blocked, and the supervisor hands out the next sample with a non-blocking `MsgReply()`. The supervisor only ever Receives and Replies, so **no model, however broken, can block the control loop**.
- **`soc_gru` / `soc_ekf`**: the GRU was trained in PyTorch and exported to **plain C99**, with no runtime, no heap and fixed work per step. `make hosttest` shows the C port matches PyTorch to **1.2 × 10⁻⁷** over 600 streaming steps.
- **Timing:** `ClockCycles()` and the syspage `qtime` give nanosecond latency histograms. `SCHED_FIFO` priorities (supervisor 40 > models 35 > telemetry 20 > load 10) with **priority inheritance** through message passing.
- **Dashboard:** zero-dependency (Python standard library server, Server-Sent Events, canvas). It is fed over UDP from a **lock-free ring** by a priority-20 telemetry thread, so networking never touches the real-time path. Record and replay are built in.

## Results, measured on the QNX 8.0 target
Fresh 30-second runs: 100 Hz loop, 10 ms deadline, numbers from the supervisor's own statistics.

| Condition | GRU latency p50 / p99 | Deadline misses |
|---|---|---|
| Idle | 17 / 112 µs | **0** of 1,065 ticks |
| CPU hog on every core, real-time priorities | **11 / 39 µs** | 2 of 3,686 (0.05 %)* |
| Same hog, naive priorities | **3,042 / 15,047 µs** | 123 of 1,033 (**11.9 %**) |
| `slay soc_gru` (crash) | fallback in the same 10 ms period | **0 ticks without an output** |

**Same code, same load:** real-time priorities keep the GRU's p99 at 39 µs, 0.4 % of the deadline. Naive priorities push the median about 275× higher, and about one deadline in eight is missed. A separate live session, the one in the video, agrees: 20 misses, all during the injected hang, 2 restarts, 1 watchdog kill; with naive priorities, a 3.1 ms median and 266 misses.

\*Measured in a VMware VM on a Windows laptop. VMware occasionally pauses the whole guest (one 320 ms tick); both misses under real-time load were of that kind, and the supervisor held its last output for that tick.

## Why QNX, and why it matters
The design rests on three properties that are first-class in the QNX microkernel:
- **fault isolation:** separate address spaces plus kernel-delivered disconnect pulses;
- **deterministic arbitration:** `SCHED_FIFO` with priority inheritance through IPC;
- **a control loop that cannot be blocked:** synchronous send, receive and reply.

The naive-priority run shows what happens without them.

For the automotive market, this turns "the network usually answers quickly" into a guarantee: **an answer every control period**, plus documented, tested behaviour for crash, hang, late answer and overload. That is what a safety case needs. The same pattern fits any ML component in a vehicle (thermal prediction, perception post-processing, motor-control tuning): put it behind a supervisor and a classical fallback.

## Challenges I ran into
- **Making sure a hung model can't block the loop.** A supervisor that `MsgSend()`s to a model is REPLY-blocked until the model replies, so a hung model would freeze the supervisor. Inverting the relationship removed the problem by design: models are clients, and the supervisor never sends.
- **Warm-up after a restart.** A respawned GRU starts from a zero hidden state and is wrong for its first ~100 steps, so the supervisor counts healthy steps before trusting it again. The EKF covers the gap.
- **Honest timing in a VM.** VMware occasionally pauses the guest. Instead of hiding those ticks, the supervisor reports them and the dashboard labels them; the HOLD path exists for exactly that case.
- **Honesty about the data.** On simulated cells the EKF is about as accurate as the GRU, because both share the circuit model. The contribution is the safety architecture, not "ML beats Kalman".

## Accomplishments that I'm proud of
- A model crash is **invisible at the output**: the fallback answers in the same tick.
- Fault detection comes from **the kernel**, not from application heartbeats.
- A neural network in plain C99, verified against PyTorch to 1.2e-7.
- One repo with the whole pipeline: data, training, C export, the QNX runtime, a live dashboard, and record and replay.

## What I learned
How much of a safety mechanism QNX provides as primitives: separate address spaces, disconnect pulses, priority inheritance and deterministic scheduling. Also that in a message-passing system, **who blocks on whom** is the most important design decision.

## What's next for SOCGuard
- Train and replay on the NASA PCoE Li-ion cells (the converter is included).
- Replace the replay sensor with an analogue front-end driver on a Raspberry Pi 5 running QNX; clients don't change.
- Add adaptive-partitioning CPU budgets for the ML process.
- Add a third, diverse estimator for 2-out-of-3 voting.
- Measure on bare-metal QNX hardware.

## Evidence of QNX use (for reviewers)
| QNX feature | Where |
|---|---|
| Resource manager + custom devctl | `src/bms_sensor.c`: `io_read` (L72), `io_devctl` (L96), `resmgr_attach` (L144); `include/bms_proto.h` L38 |
| Native message passing | `src/bms_supervisor.c`: `on_worker_msg` (L254), `on_tick` (L166); `src/worker_common.c`: `MsgSend` (L75) |
| `name_attach` / `name_open` | `src/bms_supervisor.c` L428; `src/worker_common.c` L59 |
| Kernel disconnect pulses | `src/bms_supervisor.c`: `on_pulse` (L288), `_PULSE_CODE_DISCONNECT` (L294) |
| `timer_create` + `SIGEV_PULSE` | `src/bms_supervisor.c` L442 |
| `SCHED_FIFO` + priority inheritance | `src/bms_supervisor.c` L131; `src/worker_common.c` L48 |
| `ClockCycles()` + syspage | `src/bms_supervisor.c`: `cyc2ns` (L104) |
| Watchdog + `posix_spawn` restart | `src/bms_supervisor.c`: `spawn_worker` (L134), watchdog (L187) |
| Build | `Makefile`: `qcc -Vgcc_nto$(ARCH)` |

## Build and run
QNX SDP 8.0 · target: x86_64 VMware VM · toolchain: `qcc` 12.2 (`gcc_ntox86_64`). Full steps: README, "Build and run".

## Project history
Created during the submission period (Nov 2 – Dec 15, 2026), solo. It builds on the idea of my earlier ESP32 SOC research; the model, C port, QNX architecture, dashboard and tooling were all written for this hackathon.
