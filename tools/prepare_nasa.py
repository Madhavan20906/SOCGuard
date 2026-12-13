#!/usr/bin/env python3
"""Convert a NASA PCoE Li-ion battery .mat file (e.g. B0005.mat) into SOCGuard CSV.

Download the "Battery Data Set" from the NASA Prognostics Data Repository and
cite it in the README. Only discharge cycles are used. Reference SOC is computed
by coulomb counting each discharge from full (SOC=1) using that cycle's capacity.

  python tools/prepare_nasa.py B0005.mat --cycles 0:120 --out data/train.csv
  python tools/prepare_nasa.py B0006.mat --cycles 0:3   --out data/cell_demo.csv
"""
import argparse
import numpy as np
from scipy.io import loadmat


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mat")
    ap.add_argument("--cycles", default="0:999", help="slice over discharge cycles, e.g. 0:100")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    name = [k for k in loadmat(a.mat).keys() if not k.startswith("__")][0]
    cyc = loadmat(a.mat)[name][0, 0]["cycle"][0]
    dis = [c for c in cyc if c["type"][0] == "discharge"]
    lo, hi = (int(x) for x in a.cycles.split(":"))
    dis = dis[lo:hi]

    t_off = 0.0
    with open(a.out, "w") as f:
        f.write("t,v,i,temp,soc_ref,episode\n")
        for e, c in enumerate(dis):
            d = c["data"][0, 0]
            t = d["Time"][0].astype(float)
            v = d["Voltage_measured"][0].astype(float)
            i = -d["Current_measured"][0].astype(float)          # NASA: negative = discharge
            T = d["Temperature_measured"][0].astype(float)
            cap = float(d["Capacity"][0][0])
            dt = np.diff(t, prepend=t[0])
            soc = np.clip(1.0 - np.cumsum(i * dt) / (3600 * cap), 0, 1)
            for k in range(len(t)):
                f.write("%.1f,%.4f,%.4f,%.2f,%.5f,%d\n" % (t_off + t[k], v[k], i[k], T[k], soc[k], e))
            t_off += t[-1] + 1000.0
    print("wrote", a.out, "from", len(dis), "discharge cycles")


if __name__ == "__main__":
    main()
