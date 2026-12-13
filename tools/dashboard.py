#!/usr/bin/env python3
"""SOCGuard live dashboard (runs on the Windows/Linux host).

Listens for the supervisor's UDP telemetry and plots SOC (reference, GRU, EKF,
fused output), the active source, and timing health in real time.

  pip install matplotlib
  python tools/dashboard.py --port 5005 [--log run.csv]

On the target:  ./bms_supervisor -u <host-ip>:5005
(Windows: allow python through the firewall for UDP 5005 on the VMware network.)
"""
import argparse
import collections
import json
import socket

import matplotlib.animation as animation
import matplotlib.pyplot as plt

SRC_COLOR = {"GRU": "#2e7d32", "EKF": "#ef6c00", "HOLD": "#c62828"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=5005)
    ap.add_argument("--window", type=int, default=1500, help="points shown (50 Hz -> 30 s)")
    ap.add_argument("--log", help="also write every packet to this CSV")
    a = ap.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", a.port))
    sock.setblocking(False)
    log = open(a.log, "w") if a.log else None
    if log:
        log.write("seq,ref,gru,ekf,fused,src,lat_gru_us,lat_ekf_us,jit_max_us,miss_gru,rst_gru\n")

    N = a.window
    d = {k: collections.deque(maxlen=N) for k in
         ("seq", "ref", "gru", "ekf", "fused", "src", "lat_gru", "jit")}
    last = {}

    plt.style.use("dark_background")
    fig = plt.figure(figsize=(13, 7.5))
    fig.canvas.manager.set_window_title("SOCGuard on QNX 8.0")
    gs = fig.add_gridspec(3, 1, height_ratios=[3, 0.35, 1.4], hspace=0.35)
    ax = fig.add_subplot(gs[0]); axs = fig.add_subplot(gs[1], sharex=ax); axl = fig.add_subplot(gs[2], sharex=ax)
    l_ref, = ax.plot([], [], color="#9e9e9e", lw=1.2, label="reference SOC")
    l_gru, = ax.plot([], [], color="#66bb6a", lw=1, alpha=.8, label="GRU (primary)")
    l_ekf, = ax.plot([], [], color="#ffa726", lw=1, alpha=.8, label="EKF (fallback)")
    l_fus, = ax.plot([], [], color="#ffffff", lw=2.2, label="SOCGuard output")
    ax.set_ylabel("state of charge"); ax.legend(loc="upper right", fontsize=9); ax.grid(alpha=.2)
    axs.set_yticks([]); axs.set_ylabel("source", rotation=0, ha="right", va="center")
    l_lat, = axl.plot([], [], color="#4fc3f7", lw=1, label="GRU response latency (us)")
    l_jit, = axl.plot([], [], color="#f06292", lw=1, label="tick jitter, 1 s max (us)")
    axl.axhline(10000, color="#c62828", ls="--", lw=1, label="deadline (10 ms)")
    axl.set_yscale("log"); axl.set_ylim(1, 1e5); axl.set_xlabel("sample #")
    axl.legend(loc="upper right", fontsize=8); axl.grid(alpha=.2)
    title = fig.suptitle("waiting for telemetry ...", fontsize=13)

    def update(_):
        while True:
            try:
                pkt, _ = sock.recvfrom(2048)
            except BlockingIOError:
                break
            for line in pkt.decode().splitlines():
                m = json.loads(line)
                last.update(m)
                d["seq"].append(m["seq"]); d["ref"].append(m["ref"]); d["gru"].append(m["gru"])
                d["ekf"].append(m["ekf"]); d["fused"].append(m["fused"]); d["src"].append(m["src"])
                d["lat_gru"].append(max(m["lat_gru_us"], 1)); d["jit"].append(max(m["jit_max_us"], 1))
                if log:
                    log.write(f'{m["seq"]},{m["ref"]},{m["gru"]},{m["ekf"]},{m["fused"]},{m["src"]},'
                              f'{m["lat_gru_us"]},{m["lat_ekf_us"]},{m["jit_max_us"]},{m["miss_gru"]},{m["rst_gru"]}\n')
        if not d["seq"]:
            return
        x = list(d["seq"])
        for line, k in ((l_ref, "ref"), (l_gru, "gru"), (l_ekf, "ekf"), (l_fus, "fused")):
            line.set_data(x, list(d[k]))
        l_lat.set_data(x, list(d["lat_gru"])); l_jit.set_data(x, list(d["jit"]))
        ax.set_xlim(x[0], x[-1] + 1); ax.set_ylim(-0.02, 1.05)
        axs.clear(); axs.set_yticks([])
        start, cur = x[0], d["src"][0]
        for xi, si in zip(x, d["src"]):
            if si != cur:
                axs.axvspan(start, xi, color=SRC_COLOR[cur]); start, cur = xi, si
        axs.axvspan(start, x[-1] + 1, color=SRC_COLOR[cur])
        err = abs(last["fused"] - last["ref"]) * 100
        title.set_text(f'source: {last["src"]}   SOC {last["fused"]*100:5.1f}%   |err| {err:4.2f}%   '
                       f'GRU misses {last["miss_gru"]}  restarts {last["rst_gru"]}')
        title.set_color(SRC_COLOR[last["src"]])
        if log:
            log.flush()

    _ani = animation.FuncAnimation(fig, update, interval=100, cache_frame_data=False)
    plt.show()


if __name__ == "__main__":
    main()
