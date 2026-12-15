# SOCGuard: ML battery state-of-charge with a real-time safety net, on QNX 8.0

**Category:** Automotive & Mobility · **Target:** QNX SDP 8.0, x86_64 (VMware) · **Toolchain:** `qcc` (gcc_ntox86_64)

![SOCGuard dashboard replaying telemetry recorded from the QNX 8.0 VM: the GRU misses 20 deadlines and is respawned, the EKF covers, the GRU is readmitted](docs/dashboard-demo-preview.png)

ML models estimate battery state of charge (SOC) more accurately than classical filters on real, ageing cells. Nobody puts them in a production BMS because a neural network gives no timing guarantee and no safe behaviour when it hangs, crashes or returns garbage, and a BMS that goes silent can strand a vehicle or damage a pack.

SOCGuard runs a GRU as the **primary** estimator and a 2-state EKF as a **guaranteed fallback**, each in its own QNX process. A real-time supervisor grades every inference against a hard 10 ms deadline. If the GRU misses a deadline, dies or hangs, the output switches to the EKF within one control period. The GRU is restarted, warmed up and readmitted automatically. The output never stops.

This is the *simplex architecture* (an unverified high-performance controller guarded by a verified safe one). It is built from QNX microkernel primitives rather than added on top of the OS.

## Demo

`<YouTube link>`

| Scenario | Command on target | What happens |
|---|---|---|
| Model crash | `slay soc_gru` | Kernel disconnect pulse → EKF takes over in < 1 period → GRU respawned, 100-step warm-up, readmitted |
| Model hang | `slay -s SIGUSR1 soc_gru` | GRU stalls 300 ms → deadline misses → watchdog `SIGKILL` after 20 ticks → respawn |
| Transient stall | `slay -s SIGUSR2 soc_gru` | 30 ms stall → 3 misses → EKF covers, no restart needed |
| CPU overload, RT priorities | `./bin/bms_load -p 10 &` | GRU latency unchanged (p50 ~10 µs); 2 misses in 3,686 ticks, both from VM pauses |
| CPU overload, naive priorities | supervisor `-p 10 -w 10`, then load | GRU p50 jumps to 3 ms, 12 % of deadlines missed: why priority design matters |

## Architecture

```
                    devctl (message pass)                 MsgReply(sample)        ┌──────────┐
 ┌──────────────┐ ◄────────────────────── ┌──────────────────┐ ──────────────────► │ soc_gru  │ GRU, prio 35
 │ bms_sensor   │                          │  bms_supervisor  │ ◄────────────────── └──────────┘
 │ resource mgr │ ───────────────────────► │  prio 40, 100 Hz │   MsgSend(result)   ┌──────────┐
 │/dev/bms/cell0│        sample            │  timer pulse     │ ◄─────────────────► │ soc_ekf  │ EKF, prio 35
 └──────────────┘                          │  watchdog        │                     └──────────┘
                                           │  arbitration     │ ── UDP ──► host dashboard
                                           └──────────────────┘
                     kernel: _PULSE_CODE_DISCONNECT when a worker process dies
```

**Reply-driven workers.** Workers `MsgSend()` their result and stay REPLY-blocked. The supervisor hands out the next sample with a non-blocking `MsgReply()`. The supervisor only ever Receives and Replies, so **no model can block the control loop**, however broken it is.

## QNX-specific technology (where to look)

| QNX feature | Use | File / function |
|---|---|---|
| Resource manager (`resmgr_attach`, `iofunc_*`) | Battery sensor at `/dev/bms/cell0`, with `read()` and a custom `devctl()` | `src/bms_sensor.c`: `io_read`, `io_devctl`, `main` |
| Custom devctl (`__DIOF`, `_DEVCTL_DATA`) | Binary sample transfer to the RT loop | `include/bms_proto.h`, `bms_sensor.c: io_devctl` |
| Native message passing (`MsgSend/Receive/Reply/Error`) | All supervisor ↔ worker traffic | `bms_supervisor.c: main, on_worker_msg, on_tick`; `worker_common.c: worker_main` |
| `name_attach` / `name_open` | Service discovery | `bms_supervisor.c: main`, `worker_common.c` |
| Disconnect + unblock pulses | Instant, kernel-guaranteed crash detection, no heartbeats | `bms_supervisor.c: on_pulse` |
| `timer_create` + `SIGEV_PULSE` | 100 Hz tick delivered as a message | `bms_supervisor.c: main` |
| `SCHED_FIFO` priorities + priority inheritance | Supervisor 40 > workers 35 > telemetry 20 > load 10. The sensor resmgr inherits the caller's priority. | all `set_prio` / `pthread_setschedparam` |
| `ClockCycles()` + syspage `qtime` | ns-resolution latency and jitter histograms | `bms_supervisor.c: cyc2ns, hist_add` |
| `posix_spawn` + `SIGKILL` watchdog | Process-level restart: a fault is contained to one address space | `bms_supervisor.c: spawn_worker, on_tick` |

**Why QNX and not Linux:** fault isolation between the estimators and the supervisor comes from separate address spaces plus kernel-delivered disconnect pulses. The deadline grading and arbitration rely on deterministic `SCHED_FIFO` scheduling with priority inheritance through IPC. Both are first-class properties of the QNX microkernel, and both are what ISO 26262-style designs ask of a safety mechanism.

## Results (measured on QNX 8.0, VMware x86_64)

Each row is a fresh supervisor run; numbers are the last `---- stats` block. 100 Hz loop, 10 ms deadline.

| Condition | GRU latency p50 / p99 / max | Tick jitter p99 / max | Deadline misses |
|---|---|---|---|
| Idle | 17 / 112 / 641 µs | 1.8 / 10.9 ms | **0** / 1,065 ticks |
| `bms_load` at prio 10, RT priorities (supervisor 40, workers 35) | 11 / 39 / 1,433 µs | 4.1 / 320 ms ¹ | **2** / 3,686 ticks (0.05 %) ¹ |
| `bms_load` at prio 10, naive priorities (`-p 10 -w 10`) | 3,042 / 15,047 / 20,516 µs | 5.3 / 7.0 ms | **123** / 1,033 ticks (11.9 %), 45 late |
| `slay soc_gru`: time on fallback until readmitted | ≈ 1 s (100-step warm-up) | | 0 ticks without an output |

**What this shows.** With real-time priorities, a CPU hog on every core does not touch the estimators: GRU p99 stays at 39 µs (it is even lower than idle, because the busy vCPUs never drop into idle states). Put the same code at the hog's priority and the median latency rises ~300×, to 3 ms, and one deadline in eight is missed. The code did not change; only the priority design did.

¹ **Honest caveat: this is a VM on a Windows laptop.** Windows still reports a hypervisor present, so VMware occasionally pauses the whole guest (the 320 ms tick). When that happens both estimators miss the same tick, the supervisor holds the last output for that tick and recovers on the next one. Both misses under RT load are of this kind. On bare-metal QNX hardware these pauses do not exist.

Host self-test (`make hosttest`): the C GRU matches PyTorch to **1.2e-7** max abs error over 600 streaming steps. Compute per step: GRU ≈ 1.3 µs, EKF ≈ 0.05 µs (x86 host).

## Build and run

**Requirements:** QNX SDP 8.0 (free via QNX Everywhere), a QNX 8.0 x86_64 target (VMware VM created with the QNX Toolkit for VS Code, or `mkqnximage --type=vmware`), Python 3.10+ on the host.

```bash
# 1. host: (re)train and export the model (optional: the weights are committed)
pip install torch numpy scipy
python tools/make_synthetic.py --episodes 60 --seed 1 --out data/train.csv
python tools/make_synthetic.py --episodes 1 --length 18000 --seed 99 --out data/cell_demo.csv
python tools/train_gru.py --train data/train.csv --test data/cell_demo.csv --out model/gru.pt
python tools/export_gru.py model/gru.pt --test data/cell_demo.csv
make hosttest                     # proves the C port matches PyTorch

# 2. host: cross-compile for QNX (after sourcing qnxsdp-env)
make                              # -> bin/bms_sensor bms_supervisor soc_gru soc_ekf bms_load

# 3. deploy to the target
ssh root@<target-ip> mkdir -p socguard
scp -r bin data scripts/run_demo.sh root@<target-ip>:socguard/

# 4. host: start the live dashboard (Python standard library only; opens http://localhost:8050)
python tools/dashboard.py --log run.csv
#    preview the UI without a target:  python tools/dashboard.py --demo   (clearly labelled as simulated)
#    replay a recorded run:            python tools/dashboard.py --replay run.csv

# 5. target (as root)
cd socguard && sh run_demo.sh <host-ip>
```

## Live dashboard

A browser dashboard (`tools/dashboard.py` + `dashboard.html`, no dependencies) shows:
- the output SOC and which estimator is in charge;
- a 10 ms-resolution source ribbon under the SOC chart, with fault events pinned on it;
- GRU response time and control-loop jitter on a log scale against the 10 ms deadline;
- deadline misses and restarts;
- a plain-language log of what the supervisor did ("Kernel reported soc_gru gone. Supervisor respawned it; the EKF covers its warm-up.").

It is fed by the supervisor's low-priority telemetry thread over UDP, so the dashboard can never disturb the real-time path. `--log` records a run; `--replay` plays it back.

## Data

The sensor replays one dataset row (1 s of battery time) per 10 ms tick, i.e. **100× faster than real time**, so a full charge cycle fits in a short demo. The control-loop timing is real; only the battery's clock is compressed.

The default dataset is **simulated** (`tools/make_synthetic.py`: an equivalent-circuit cell with OCV curve, R0, one RC pair, ±5 % capacity spread, sensor noise). Because the EKF uses the same circuit structure, it is near-optimal on this data. The GRU's accuracy advantage appears on real cells. `tools/prepare_nasa.py` converts the NASA PCoE Li-ion Battery Data Set (B0005–B0018) into the same CSV format for training and replay.

## Limitations and next steps

- The sensor replays recorded data. A production port replaces `current_sample()` with an AFE driver (e.g. SPI/I2C on a Raspberry Pi 5 BSP). No client changes.
- GRU warm-up after restart uses a zero hidden state. Checkpointing the hidden state to shared memory would cut the fallback window.
- Next: adaptive partitioning budgets for the ML partition, and a third, diverse estimator for 2-out-of-3 voting.

## Project history

Created during the QNX Global Hackathon submission period (Nov 2 – Dec 15, 2026). All code in this repository was written for this submission. The GRU idea extends the author's earlier ESP32 SOC research, but the model, C port, QNX architecture and tooling are new.

## License

MIT, see [LICENSE](LICENSE).
