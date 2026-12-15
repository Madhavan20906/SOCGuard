# Video script: SOCGuard (target 2:45, hard limit 3:00)

**Setup before recording:** VM running, two target shells open, `python tools/dashboard.py --log run.csv` open in the browser on the host (full screen, 30 s window), OBS (or the Xbox Game Bar, Win+G) recording the screen. Speak over it; no music.
Layout: dashboard on the left half, target shells stacked on the right half.

| Time | Screen | Say (in your own words) |
|---|---|---|
| 0:00–0:15 | Title slide or README header | "Neural networks estimate EV battery charge better than classical filters, but nobody ships them in a BMS, because a network can crash or hang and a BMS must never go silent. SOCGuard fixes that on QNX 8.0." |
| 0:15–0:40 | README architecture diagram | "Three processes: a sensor resource manager, a GRU model, and a Kalman-filter fallback. A 100 Hz supervisor grades every inference against a 10 ms deadline. The models are message-passing clients, so the supervisor only receives and replies. A broken model can never block it." |
| 0:40–0:55 | Shell: `sh run_demo.sh <host-ip>` then `cat /dev/bms/cell0` | "The sensor is a QNX resource manager, a real device in the pathname space." Show the dashboard: green GRU band, output tracking reference. |
| 0:55–1:25 | Shell 2: `slay soc_gru` | "Now I kill the neural network." Point at the dashboard: the ribbon turns amber, the white output line doesn't jump, and the right panel says "Kernel reported soc_gru gone…". Point at the log: "KERNEL: connection lost → respawning", "warming up", "SOURCE EKF → GRU". "The kernel told the supervisor the instant the process died. No heartbeats. The output never stopped." |
| 1:25–1:50 | `slay -s SIGUSR1 soc_gru` | "Worse: the model hangs, burning CPU." Show deadline misses, then "WATCHDOG … SIGKILL", respawn. "After 20 missed deadlines the watchdog kills it; the fallback covered every tick." |
| 1:50–2:20 | `./bin/bms_load -p 10 &` | "Now a CPU hog on every core, like heavy infotainment sharing the chip." Show the stats line: GRU p50 still ~10 µs, misses ≈ 0. Then restart the supervisor with `-p 10 -w 10`: p50 jumps to ~3 ms, misses climb past 100. "Same code, but priority design is the difference. That's what an RTOS gives you." |
| 2:20–2:40 | README results table | Read 2–3 numbers: GRU p99 latency, jitter under load, crash-to-fallback time. |
| 2:40–2:55 | README "Evidence of QNX use" table | "Resource manager, message passing, pulses, priority inheritance, ClockCycles. The safety mechanism is built from QNX primitives. Code and numbers are on GitHub." |

**Tip:** the dashboard is the hero of this video. Keep it on screen as much as possible, and put the target shells in a narrow strip on the right.

**Rules:** under 3:00, uploaded to YouTube as **Public**, no copyrighted music, no third-party logos. Record 2–3 takes and keep the cleanest. Don't edit for polish; edit for time.
