<div align="center">

# SOCGuard

### A neural battery estimator you could trust in a car: supervised every 10 ms by QNX 8.0, with a fallback that never misses a beat

[![Category: Automotive & Mobility](https://img.shields.io/badge/QNX_Global_Hackathon-Automotive_%26_Mobility-0C5F63)](https://qnx.devpost.com/)
[![Bonus: Best use of QNX-specific Technologies](https://img.shields.io/badge/Bonus-Best_use_of_QNX--specific_Technologies-0B6CB0)](https://qnx.devpost.com/)
[![QNX SDP 8.0](https://img.shields.io/badge/QNX_SDP-8.0-171C1E)](https://qnx.software/en/developers/get-started/qnx-everywhere)
[![License: MIT](https://img.shields.io/badge/License-MIT-4D585C)](LICENSE)

**[Demo video (2:56)](https://youtu.be/ywLX0Q7WM6M)** · **[How it uses QNX](#qnx-specific-technology-where-to-look)** · **[Results](#results-measured-on-the-qnx-80-target)** · **[Build and run](#build-and-run)**

![SOCGuard dashboard with telemetry from the QNX 8.0 target: the GRU misses 20 deadlines, the watchdog kills and respawns it, the EKF covers, the GRU is readmitted](docs/dashboard-demo-preview.png)

</div>

| | |
|---|---|
| **Category** | Automotive & Mobility |
| **Bonus prize** | Best use of QNX-specific Technologies |
| **QNX version** | QNX SDP 8.0 (QNX Everywhere licence) |
| **Target** | QNX 8.0 x86_64, VMware VM built with `mkqnximage --type=vmware` |
| **Toolchain** | `qcc` 12.2, `-Vgcc_ntox86_64`, from the SDP on a Windows 11 host |
| **Proof it runs on QNX** | [Live video from the target](https://youtu.be/ywLX0Q7WM6M), [supervisor logs and measured results](#results-measured-on-the-qnx-80-target), [file-by-file QNX evidence](#qnx-specific-technology-where-to-look) |

---

## In one minute

Machine-learning models estimate a battery's **state of charge (SOC)** better than classical filters on real, ageing cells. They are still kept out of production battery management systems (BMS), because a neural network gives no timing guarantee and no safe behaviour when it hangs, crashes or returns late. A BMS that goes silent can strand a vehicle or damage a pack.

**SOCGuard makes the ML estimator safe to use.** It runs a GRU neural network as the **primary** estimator and a 2-state extended Kalman filter (EKF) as a **guaranteed fallback**, each in its own QNX process. A hard-real-time supervisor grades every answer against a **10 ms deadline**:

- If the GRU is on time and healthy, its estimate drives the output.
- If it is late, hung or dead, the EKF's estimate is used **in the same control period**.
- If both miss the same tick, the output **holds its last value** for that tick.
- A crashed or hung GRU is killed, respawned, warmed up and readmitted automatically.

**The output never stops.** This is the *simplex architecture* from safety-critical control (an unverified high-performance component guarded by a verified simple one), built directly from QNX microkernel primitives rather than added on top of the OS.

## What the judges will see

| | Live on the QNX 8.0 target | What happens |
|---|---|---|
| **Crash** | `slay soc_gru` | The kernel sends the supervisor a disconnect pulse. The EKF covers the same tick, the GRU is respawned, warms up for 1 s and is readmitted. |
| **Hang** | `slay -s SIGUSR1 soc_gru` | The GRU stalls. Every missed tick is covered by the EKF; after 20 misses in a row the watchdog sends `SIGKILL` and respawns it. |
| **Overload, real-time priorities** | `./bin/bms_load -p 10 &` | A CPU hog on every core. Supervisor at 40 and estimators at 35 are untouched: latency stays in microseconds, no new deadline misses. |
| **Overload, naive priorities** | supervisor `-p 10 -w 10` | Same code, same hog, but the estimators now share the hog's priority. Median latency jumps from ~20 µs to ~3 ms and deadline misses pile up. |

All four are in the [demo video](https://youtu.be/ywLX0Q7WM6M), recorded live from the QNX 8.0 VM, with the dashboard badge reading **"Live from QNX target"**.

---

## Architecture

```mermaid
flowchart LR
    subgraph QNX["QNX 8.0 target"]
        S["bms_sensor<br/>resource manager<br/>/dev/bms/cell0"]
        SUP["bms_supervisor<br/>SCHED_FIFO 40<br/>100 Hz timer pulse<br/>deadline grading · arbitration<br/>watchdog · respawn"]
        G["soc_gru<br/>GRU neural net<br/>SCHED_FIFO 35"]
        E["soc_ekf<br/>2-state EKF<br/>SCHED_FIFO 35"]
        T["telemetry thread<br/>SCHED_FIFO 20"]
        K(["microkernel"])
    end
    D["Host dashboard<br/>tools/dashboard.py"]

    SUP -- "devctl(DCMD_BMS_GET_SAMPLE)" --> S
    G -- "MsgSend(result)" --> SUP
    SUP -- "MsgReply(next sample)" --> G
    E -- "MsgSend(result)" --> SUP
    SUP -- "MsgReply(next sample)" --> E
    K -. "_PULSE_CODE_DISCONNECT<br/>when a worker dies" .-> SUP
    K -. "timer pulse every 10 ms" .-> SUP
    SUP --> T -- "UDP JSON" --> D
```

**Four processes, one deadline.** The supervisor owns the 100 Hz loop. The sensor is a real QNX resource manager, so a production port only swaps its data source for an analogue front-end driver; no client changes. Each estimator lives in its own address space, so a fault in the neural net cannot corrupt the supervisor or the fallback.

### The reply-driven worker pattern (why no model can block the loop)

Workers never get *called*. Each worker `MsgSend()`s its last result and stays **REPLY-blocked**. The supervisor hands it the next sample with a non-blocking `MsgReply()`. The supervisor therefore only ever Receives and Replies, and **no model, however broken, can block the control loop**.

```mermaid
sequenceDiagram
    autonumber
    participant K as Kernel timer
    participant SUP as Supervisor (prio 40)
    participant G as soc_gru (prio 35)
    participant E as soc_ekf (prio 35)
    K->>SUP: timer pulse (tick n)
    SUP->>SUP: grade tick n-1 results against the 10 ms deadline
    SUP->>SUP: arbitrate: GRU if healthy and on time, else EKF, else HOLD
    SUP->>G: MsgReply(sample n), non-blocking
    SUP->>E: MsgReply(sample n), non-blocking
    G->>SUP: MsgSend(estimate n), stays REPLY-blocked
    E->>SUP: MsgSend(estimate n), stays REPLY-blocked
    Note over SUP,G: A dead worker becomes a kernel disconnect pulse, not a timeout
```

### Fault handling

```mermaid
stateDiagram-v2
    [*] --> Warmup: GRU spawned
    Warmup --> GRU: 100 healthy steps
    GRU --> EKF: deadline miss or not trusted
    EKF --> GRU: GRU on time again
    GRU --> Respawn: disconnect pulse (crash)
    EKF --> Respawn: 20 misses in a row, watchdog SIGKILL
    Respawn --> Warmup: posix_spawn
    note right of EKF
        If the EKF also misses the tick,
        the output HOLDs its last value
        for that tick only
    end note
```

---

## QNX-specific technology (where to look)

Every row points to the exact code. This is the evidence for **Technological Implementation** and the **Best use of QNX-specific Technologies** bonus.

| QNX feature | What SOCGuard uses it for | Where |
|---|---|---|
| **Resource manager** (`resmgr_attach`, `iofunc_*`) | The battery sensor is a filesystem device, `/dev/bms/cell0`, serving `read()` (text) and `devctl()` (binary) | [`src/bms_sensor.c`](src/bms_sensor.c): `io_read` (L72), `io_devctl` (L96), `resmgr_attach` (L144) |
| **Custom devctl** (`__DIOF`) | Zero-parse binary sample transfer into the real-time loop | [`include/bms_proto.h`](include/bms_proto.h) L38 `DCMD_BMS_GET_SAMPLE` |
| **Native message passing** (`MsgSend` / `MsgReceive` / `MsgReply` / `MsgError`) | All supervisor ↔ worker traffic, in the reply-driven pattern above | [`src/bms_supervisor.c`](src/bms_supervisor.c): `on_worker_msg` (L254), `on_tick` (L166); [`src/worker_common.c`](src/worker_common.c): `worker_main` (L40), `MsgSend` (L75) |
| **`name_attach` / `name_open`** | Service discovery between the processes | [`src/bms_supervisor.c`](src/bms_supervisor.c) L428; [`src/worker_common.c`](src/worker_common.c) L59 |
| **Kernel disconnect and unblock pulses** | Crash detection by the kernel itself, with no heartbeats or polling | [`src/bms_supervisor.c`](src/bms_supervisor.c): `on_pulse` (L288), `_PULSE_CODE_DISCONNECT` (L294) |
| **`timer_create` + `SIGEV_PULSE`** | The 100 Hz tick arrives as a message on the same channel as the workers | [`src/bms_supervisor.c`](src/bms_supervisor.c) L442 |
| **`SCHED_FIFO` priorities + priority inheritance** | Supervisor 40 > workers 35 > telemetry 20 > load 10. The sensor resource manager inherits the caller's priority. | [`src/bms_supervisor.c`](src/bms_supervisor.c) L131, [`src/worker_common.c`](src/worker_common.c) L48 |
| **`ClockCycles()` + system page** | Nanosecond-resolution latency and jitter histograms | [`src/bms_supervisor.c`](src/bms_supervisor.c): `cyc2ns` (L104), `hist_add` |
| **`posix_spawn` + `SIGKILL` watchdog** | Process-level restart: a fault stays inside one address space | [`src/bms_supervisor.c`](src/bms_supervisor.c): `spawn_worker` (L134), watchdog in `on_tick` (L187) |

**Why QNX and not Linux.** Three properties carry the whole design:
- **Fault isolation:** separate address spaces plus kernel-delivered disconnect pulses.
- **Deterministic arbitration:** `SCHED_FIFO` scheduling with priority inheritance through IPC.
- **A blocking-free control loop:** the synchronous send/receive/reply model.

All three are first-class properties of the QNX microkernel, and they are what ISO 26262-style designs ask of a safety mechanism. The naive-priority experiment below shows what happens when the priority design is removed.

---

## Results (measured on the QNX 8.0 target)

**Fresh 30-second runs** (100 Hz loop, 10 ms deadline; numbers are the supervisor's own `---- stats` block):

| Condition | GRU latency p50 / p99 / max | Tick jitter p99 / max | Deadline misses |
|---|---|---|---|
| Idle | 17 / 112 / 641 µs | 1.8 / 10.9 ms | **0** of 1,065 ticks |
| CPU hog on every core (prio 10), real-time priorities (supervisor 40, workers 35) | **11 / 39** / 1,433 µs | 4.1 / 320 ms ¹ | **2** of 3,686 ticks (0.05 %) ¹ |
| Same hog, naive priorities (`-p 10 -w 10`) | **3,042 / 15,047** / 20,516 µs | 5.3 / 7.0 ms | **123** of 1,033 ticks (11.9 %), 45 late |
| `slay soc_gru`: fallback until readmitted | ≈ 1 s (100-step warm-up) | | **0 ticks without an output** |

**Second, independent session** (the live recording in the video; full logs from the target):

| Condition | GRU latency | Deadline misses | Supervisor events |
|---|---|---|---|
| Real-time priorities, through a crash, a hang and the CPU hog | p50 16–29 µs across the stats blocks | 20, all during the injected hang | `KERNEL: soc_gru (pid …) connection lost -> process gone, respawning`; `WATCHDOG: soc_gru missed 20 deadlines in a row -> SIGKILL pid …`; restarts 2, watchdog kills 1 |
| Same hog, naive priorities | p50 3,104 µs | 266 | output flapped GRU ↔ HOLD on every late tick |

**What this shows.** With real-time priorities, a CPU hog on every core does not touch the estimators: GRU p99 stays at 39 µs, under 0.5 % of the deadline. Put the *same code* at the hog's priority and the median rises about 275× to 3 ms, and 11.9 % of deadlines are missed. The code did not change; only the priority design did. Two separate sessions agree.

¹ **Honest caveat: this is a VM on a Windows laptop.** VMware occasionally pauses the whole guest (the 320 ms tick). When that happens, both estimators miss the same tick, the supervisor holds the last output for that tick and recovers on the next one. Both misses under real-time load were of this kind. Bare-metal QNX hardware does not have these pauses.

**Numerical fidelity:** the host self-test (`make hosttest`) shows the hand-written C GRU matches PyTorch to **1.2 × 10⁻⁷** maximum absolute error over 600 streaming steps. Compute per step on an x86 host: GRU ≈ 1.3 µs, EKF ≈ 0.05 µs.

---

## The product, not just the kernel demo

SOCGuard is a complete pipeline, from training to the live view:

| Piece | What it does | Where |
|---|---|---|
| **Training and export** | Synthetic equivalent-circuit cell data, or the NASA PCoE Li-ion dataset. Train a GRU in PyTorch and export the weights to a C header. | [`tools/make_synthetic.py`](tools/make_synthetic.py), [`tools/prepare_nasa.py`](tools/prepare_nasa.py), [`tools/train_gru.py`](tools/train_gru.py), [`tools/export_gru.py`](tools/export_gru.py) |
| **Dependency-free C inference** | PyTorch-semantics GRU in C99, plus a 2-state Thevenin EKF | [`src/gru.c`](src/gru.c), [`src/ekf.c`](src/ekf.c) |
| **Target processes** | Sensor resource manager, supervisor, two workers, a CPU-load generator for experiments | [`src/`](src/) |
| **Live dashboard** | Python standard library only. It shows the output SOC and who is in charge, a source ribbon with fault pins, latency against the deadline, misses, restarts and a plain-language event log ("Kernel reported soc_gru gone. Supervisor respawned it; the EKF covers its warm-up."). | [`tools/dashboard.py`](tools/dashboard.py), [`tools/dashboard.html`](tools/dashboard.html) |
| **Record and replay** | `--log run.csv` records a live session; `--replay` plays it back, labelled as a replay | [`tools/dashboard.py`](tools/dashboard.py) |
| **One-command demo** | Starts the sensor and supervisor on the target and points telemetry at the host | [`scripts/run_demo.sh`](scripts/run_demo.sh) |

The dashboard is fed by a **low-priority telemetry thread** (prio 20) over UDP, so the user interface can never disturb the real-time path. Its mode badge always says what it shows: *Live from QNX target*, *Replaying a recorded run*, or *Simulated*.

---

## Build and run

**You need:**
- **QNX SDP 8.0** (free for non-commercial use through [QNX Everywhere](https://qnx.software/en/developers/get-started/qnx-everywhere));
- **a QNX 8.0 x86_64 target** (a VMware VM from the QNX Toolkit for VS Code, or `mkqnximage --type=vmware`);
- **Python 3.10+** on the host.

**Toolchain:** `qcc -Vgcc_ntox86_64` (GCC 12.2) from the SDP.

```bash
# 1. host: cross-compile for QNX 8.0 (after qnxsdp-env.bat / qnxsdp-env.sh)
make                               # -> bin/bms_sensor bms_supervisor soc_gru soc_ekf bms_load

# 2. host: optional, prove the C GRU matches PyTorch (plain gcc)
make hosttest

# 3. deploy to the target
ssh qnxuser@<target-ip> mkdir -p socguard
scp -r bin data scripts/run_demo.sh qnxuser@<target-ip>:socguard/

# 4. host: start the live dashboard -> http://localhost:8050
python tools/dashboard.py --log run.csv

# 5. target, as root
cd socguard && sh run_demo.sh <host-ip>
```

**Try the fault scenarios** (on the target, as root, while the dashboard is open):

```sh
slay soc_gru                          # crash   -> EKF covers, GRU respawned and readmitted
slay -s SIGUSR1 soc_gru               # hang    -> watchdog SIGKILL after 20 misses, respawn
slay -s SIGUSR2 soc_gru               # 30 ms stall -> EKF covers 3 ticks, no restart
./bin/bms_load -p 10 &                # CPU hog -> latency unchanged at real-time priorities
./bin/bms_supervisor -p 10 -w 10 -u <host-ip>:5005   # naive priorities -> misses pile up
```

**Supervisor options:** `-p` supervisor priority (40), `-w` worker priority (35), `-t` telemetry priority (20), `-P` period in µs (10000), `-H` hang threshold for the watchdog (20 ticks), `-W` warm-up steps (100), `-u host:port` telemetry destination.

**Retrain the model** (optional; the weights are committed in [`model/gru_weights.h`](model/gru_weights.h)):

```bash
pip install torch numpy scipy
python tools/make_synthetic.py --episodes 60 --seed 1 --out data/train.csv
python tools/make_synthetic.py --episodes 1 --length 18000 --seed 99 --out data/cell_demo.csv
python tools/train_gru.py --train data/train.csv --test data/cell_demo.csv --out model/gru.pt
python tools/export_gru.py model/gru.pt --test data/cell_demo.csv
```

**Preview without a target:** `python tools/dashboard.py --demo` (clearly labelled as simulated).

---

## How SOCGuard answers the judging criteria

| Criterion | The short answer | Evidence |
|---|---|---|
| **Technological Implementation** | Four cooperating QNX processes using resource managers, native message passing, kernel pulses, timer pulses, `SCHED_FIFO` with priority inheritance and process-level restart. A GRU in C99 matches PyTorch to 1.2e-7. | [QNX evidence table](#qnx-specific-technology-where-to-look), [results](#results-measured-on-the-qnx-80-target), [`src/`](src/) |
| **Design** | A complete product: training pipeline, target runtime, live dashboard with honest mode labels, record and replay, one-command demo, plain-language event log | [The product](#the-product-not-just-the-kernel-demo), [video](https://youtu.be/ywLX0Q7WM6M) |
| **Potential Impact** | A credible path for ML estimators into safety-relevant automotive ECUs: the ML model can be as clever as it likes, because the supervisor guarantees an answer every 10 ms | [Why it matters](#why-it-matters) |
| **Innovation & AI Creativity** | The simplex safety pattern applied to ML on a microkernel, with a reply-driven worker pattern in which no model can block the loop and the kernel itself detects crashes | [Architecture](#architecture) |

## Why it matters

- **SOC accuracy is range, safety margin and battery life.** Estimation error forces conservative margins, which means wasted usable capacity, pessimistic range figures and avoidable deep cycling. ML estimators reduce that error on real, ageing cells, but only if they can be deployed safely.
- **The barrier is timing and failure behaviour, not accuracy.** A safety case cannot rest on "the network usually answers quickly". SOCGuard turns "usually" into a guarantee: there is an answer every control period, and a documented, tested behaviour for crash, hang, late answer and overload.
- **The same pattern generalises.** Any ML component in a vehicle (perception post-processing, thermal prediction, motor control tuning) can sit behind a supervisor and a classical fallback in the same way. QNX already runs in a very large installed base of vehicles, so the building blocks are already where this needs to run.

---

## Repository layout

```
include/bms_proto.h        shared message and devctl definitions
src/bms_sensor.c           resource manager /dev/bms/cell0 (read + devctl)
src/bms_supervisor.c       100 Hz loop, deadline grading, arbitration, watchdog, respawn, telemetry
src/worker_common.c        reply-driven worker loop shared by both estimators
src/soc_gru.c, gru.c       GRU worker and C99 GRU inference
src/soc_ekf.c, ekf.c       EKF worker and 2-state Thevenin EKF
src/bms_load.c             CPU-load generator for the overload experiments
model/gru_weights.h        exported weights (H = 32), gru_testvec.h for the self-test
test/host_selftest.c       C vs PyTorch equivalence test (make hosttest)
tools/                     data generation, NASA converter, training, export, dashboard
scripts/run_demo.sh        one-command target start-up
```

## Data

The sensor replays one dataset row (1 s of battery time) per 10 ms tick, which is **100× faster than real time**, so a full charge cycle fits in a short demo. The control-loop timing is real; only the battery's clock is compressed.

The default dataset is **simulated** ([`tools/make_synthetic.py`](tools/make_synthetic.py)): an equivalent-circuit cell with an OCV curve, R0, one RC pair, ±5 % capacity spread and sensor noise. Because the EKF uses the same circuit structure, it is near-optimal on this data; the GRU's accuracy advantage appears on real cells. [`tools/prepare_nasa.py`](tools/prepare_nasa.py) converts the NASA PCoE Li-ion Battery Data Set (B0005–B0018) into the same CSV format for training and replay.

## Limitations and next steps

- The sensor replays recorded data. A production port replaces `current_sample()` with an analogue front-end driver (for example SPI/I²C on a Raspberry Pi 5 BSP); clients do not change.
- After a restart the GRU warms up from a zero hidden state. Checkpointing the hidden state to shared memory would shorten the fallback window.
- Measured in a VM. Bare-metal measurements on a QNX board are the next step.
- Next: adaptive-partitioning budgets for the ML partition, and a third, diverse estimator for 2-out-of-3 voting.

## Project history and credits

Created during the QNX Global Hackathon submission period (Nov 2 – Dec 15, 2026). All code in this repository was written for this submission, solo, by Madhavan P. The GRU idea extends the author's earlier ESP32 SOC research; the model, C port, QNX architecture and tooling are new.

Third-party material:
- **PyTorch** (training only, not on the target);
- **NumPy / SciPy** (data tools);
- **NASA PCoE Li-ion Battery Data Set** (optional, via `prepare_nasa.py`).

## License

MIT, see [LICENSE](LICENSE).
