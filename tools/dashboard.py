#!/usr/bin/env python3
"""SOCGuard live dashboard (host side, Python standard library only).

Receives the supervisor's UDP telemetry and serves a live browser dashboard.

  python tools/dashboard.py                      # live: target runs  bms_supervisor -u <host-ip>:5005
  python tools/dashboard.py --log run.csv        # live + record every packet
  python tools/dashboard.py --replay run.csv     # replay a recorded run
  python tools/dashboard.py --demo               # simulated telemetry with scripted faults (UI preview only)

Opens http://localhost:8050 in your browser. Windows: allow Python through the
firewall for UDP 5005 on the VMware network adapter.
"""
import argparse
import csv
import json
import math
import os
import queue
import random
import socket
import threading
import time
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
FIELDS = ["seq", "ref", "gru", "ekf", "fused", "src", "gru_ok", "ekf_ok", "lat_gru_us", "lat_ekf_us",
          "jit_max_us", "miss_gru", "miss_ekf", "rst_gru", "rst_ekf"]


class Hub:
    """Fan-out of telemetry lines to every connected browser."""

    def __init__(self):
        self.clients, self.lock = [], threading.Lock()
        self.mode, self.source = "live", ""

    def add(self):
        q = queue.Queue(maxsize=5000)
        with self.lock:
            self.clients.append(q)
        return q

    def drop(self, q):
        with self.lock:
            if q in self.clients:
                self.clients.remove(q)

    def publish(self, line: str):
        with self.lock:
            for q in self.clients:
                try:
                    q.put_nowait(line)
                except queue.Full:
                    pass


HUB = Hub()


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            with open(os.path.join(HERE, "dashboard.html"), "rb") as fh:
                body = fh.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif self.path == "/events":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            q = HUB.add()
            try:
                hello = json.dumps({"mode": HUB.mode, "source": HUB.source})
                self.wfile.write(f"event: hello\ndata: {hello}\n\n".encode())
                self.wfile.flush()
                while True:
                    batch = [q.get(timeout=15)]
                    while len(batch) < 50:
                        try:
                            batch.append(q.get_nowait())
                        except queue.Empty:
                            break
                    self.wfile.write(("data: [" + ",".join(batch) + "]\n\n").encode())
                    self.wfile.flush()
            except queue.Empty:
                try:
                    self.wfile.write(b": keepalive\n\n")
                except OSError:
                    pass
            except OSError:
                pass
            finally:
                HUB.drop(q)
        else:
            self.send_error(404)


def run_live(port: int, log_path: str):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", port))
    log = open(log_path, "w", newline="") if log_path else None
    writer = csv.writer(log) if log else None
    if writer:
        writer.writerow(FIELDS)
    while True:
        pkt, _ = sock.recvfrom(4096)
        for line in pkt.decode(errors="replace").splitlines():
            line = line.strip()
            if not line:
                continue
            HUB.publish(line)
            if writer:
                try:
                    m = json.loads(line)
                    writer.writerow([m.get(k, "") for k in FIELDS])
                    log.flush()
                except ValueError:
                    pass


def run_replay(path: str, speed: float):
    while True:
        with open(path, newline="") as fh:
            rows = list(csv.DictReader(fh))
        for r in rows:
            m = {}
            for k, v in r.items():
                if k == "src":
                    m[k] = v
                else:
                    try:
                        m[k] = float(v) if "." in v else int(v)
                    except ValueError:
                        m[k] = 0
            HUB.publish(json.dumps(m))
            time.sleep(0.02 / speed)


def run_demo():
    """Simulated telemetry following the real demo script. Labelled DEMO in the UI."""
    data = os.path.join(HERE, "..", "data", "cell_demo.csv")
    with open(data, newline="") as fh:
        refs = [float(r["soc_ref"]) for r in csv.DictReader(fh)]
    rnd = random.Random(7)
    seq, k = 0, 0
    miss_g = rst_g = 0
    warm_until = -1
    period = 60.0
    t0 = time.time()
    while True:
        t = (time.time() - t0) % period
        ref = refs[(seq // 1) % len(refs)]
        gru = ref + 0.0025 * math.sin(seq / 900.0) + rnd.gauss(0, 0.0004)
        ekf = ref - 0.0020 * math.sin(seq / 1300.0 + 1.0) + rnd.gauss(0, 0.0003)
        jit = rnd.uniform(8, 45)
        lat = rnd.uniform(9, 22)
        src, gru_ok = "GRU", 1
        if 12.0 <= t < 12.02 and warm_until < 0:          # crash
            rst_g += 1
            warm_until = t + 1.3
        if 25.0 <= t < 25.2:                               # hang: misses then watchdog kill
            miss_g += 1
            src, gru_ok, lat = "EKF", 0, 0
        if 25.2 <= t < 25.22 and warm_until < 0:
            rst_g += 1
            warm_until = t + 1.3
        if 0 <= warm_until and t < warm_until:
            src, gru_ok = "EKF", 0
            if t < warm_until - 1.0:
                lat = 0
        elif warm_until >= 0 and t >= warm_until:
            warm_until = -1
        if 38 <= t < 47:                                   # load, RT priorities
            jit = rnd.uniform(20, 80)
            lat = rnd.uniform(12, 30)
        if 48 <= t < 57:                                   # load, naive priorities
            jit = rnd.uniform(1500, 9000)
            lat = rnd.uniform(800, 14000)
            if lat > 10000:
                miss_g += 1
                src, gru_ok = "EKF", 0
        fused = gru if src == "GRU" else ekf
        if t < 0.05 and k > 0:
            miss_g = rst_g = 0
        m = {"seq": seq, "ref": round(ref, 4), "gru": round(gru, 4), "ekf": round(ekf, 4),
             "fused": round(fused, 4), "src": src, "gru_ok": gru_ok, "ekf_ok": 1,
             "lat_gru_us": round(lat, 1), "lat_ekf_us": round(rnd.uniform(3, 7), 1),
             "jit_max_us": round(jit, 1), "miss_gru": miss_g, "miss_ekf": 0,
             "rst_gru": rst_g, "rst_ekf": 0}
        HUB.publish(json.dumps(m))
        seq += 2
        k += 1
        time.sleep(0.02)


def main():
    ap = argparse.ArgumentParser(description="SOCGuard live dashboard")
    ap.add_argument("--port", type=int, default=5005, help="UDP telemetry port (live mode)")
    ap.add_argument("--http", type=int, default=8050, help="dashboard web port")
    ap.add_argument("--log", help="record live telemetry to this CSV")
    ap.add_argument("--replay", help="replay a CSV recorded with --log")
    ap.add_argument("--speed", type=float, default=1.0, help="replay speed")
    ap.add_argument("--demo", action="store_true", help="simulated telemetry (UI preview, not real data)")
    ap.add_argument("--no-browser", action="store_true")
    a = ap.parse_args()

    if a.demo:
        HUB.mode, HUB.source = "demo", "simulated telemetry"
        target = run_demo
        args = ()
    elif a.replay:
        HUB.mode, HUB.source = "replay", os.path.basename(a.replay)
        target, args = run_replay, (a.replay, a.speed)
    else:
        HUB.mode, HUB.source = "live", f"UDP :{a.port}"
        target, args = run_live, (a.port, a.log)
    threading.Thread(target=target, args=args, daemon=True).start()

    srv = ThreadingHTTPServer(("127.0.0.1", a.http), Handler)
    url = f"http://localhost:{a.http}"
    print(f"SOCGuard dashboard: {url}   ({HUB.mode}: {HUB.source})   Ctrl+C to stop")
    if not a.no_browser:
        threading.Timer(0.6, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
