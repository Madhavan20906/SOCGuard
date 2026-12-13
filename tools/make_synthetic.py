#!/usr/bin/env python3
"""Generate synthetic Li-ion cell data (equivalent-circuit model: OCV + R0 + one RC pair).

Output CSV columns: t,v,i,temp,soc_ref   (current > 0 = discharge, dt = 1 s)

  python tools/make_synthetic.py --episodes 60 --seed 1 --out data/train.csv
  python tools/make_synthetic.py --episodes 1  --seed 99 --out data/cell_demo.csv

This is SIMULATED data. Say so in the README/video. Use tools/prepare_nasa.py
for real measured cells.
"""
import argparse
import numpy as np

OCV = np.array([3.00, 3.45, 3.55, 3.62, 3.68, 3.74, 3.81, 3.90, 3.98, 4.07, 4.18])  # mirrors src/ocv.h
SOC_GRID = np.linspace(0, 1, len(OCV))


def episode(rng, length, t0):
    q_ah = 2.0 * rng.uniform(0.95, 1.05)       # cell-to-cell capacity spread
    r0, r1, c1 = 0.05, 0.03, 1000.0
    soc = rng.uniform(0.6, 1.0)
    v1, temp = 0.0, rng.uniform(20, 30)
    rows, cur, seg_left = [], 0.0, 0
    for k in range(length):
        if seg_left <= 0:
            seg_left = int(rng.uniform(30, 600))
            if soc < 0.2:
                cur = -rng.uniform(0.5, 1.5)                  # charge
            elif soc > 0.9:
                cur = rng.choice([0.0, rng.uniform(0.5, 4.0)])
            else:
                cur = rng.choice([0.0, rng.uniform(0.3, 4.0), rng.uniform(0.3, 4.0), -rng.uniform(0.3, 1.5)])
        seg_left -= 1
        i = cur + rng.normal(0, 0.05) * (cur != 0)            # load ripple
        soc = float(np.clip(soc - i / (3600 * q_ah), 0, 1))
        v1 += (-v1 / (r1 * c1) + i / c1)
        temp += 0.002 * i * i - 0.001 * (temp - 25) + rng.normal(0, 0.01)
        r0_t = r0 * (1 + 0.01 * (25 - temp))
        v = np.interp(soc, SOC_GRID, OCV) - i * r0_t - v1
        rows.append((t0 + k, v + rng.normal(0, 0.003), i + rng.normal(0, 0.01),
                     temp + rng.normal(0, 0.2), soc))
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--episodes", type=int, default=60)
    ap.add_argument("--length", type=int, default=6000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    rng = np.random.default_rng(a.seed)
    with open(a.out, "w") as f:
        f.write("t,v,i,temp,soc_ref,episode\n")
        for e in range(a.episodes):
            for r in episode(rng, a.length, e * a.length):
                f.write("%.1f,%.4f,%.4f,%.2f,%.5f,%d\n" % (*r, e))
    print("wrote", a.out)


if __name__ == "__main__":
    main()
