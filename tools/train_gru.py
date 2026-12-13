#!/usr/bin/env python3
"""Train the streaming SOC GRU (inputs: voltage, current, temperature).

Trains on random windows with a burn-in: loss is only taken after BURN steps,
which matches the supervisor's warm-up period after a GRU restart (-W flag).

  python tools/train_gru.py --train data/train.csv --test data/cell_demo.csv --out model/gru.pt
"""
import argparse
import numpy as np
import torch
import torch.nn as nn


class SocGRU(nn.Module):
    def __init__(self, hidden=32):
        super().__init__()
        self.gru = nn.GRU(3, hidden, batch_first=True)
        self.fc = nn.Linear(hidden, 1)

    def forward(self, x, h=None):
        y, h = self.gru(x, h)
        return torch.sigmoid(self.fc(y)).squeeze(-1), h


def load(path):
    d = np.genfromtxt(path, delimiter=",", names=True)
    X = np.stack([d["v"], d["i"], d["temp"]], 1).astype(np.float32)
    return X, d["soc_ref"].astype(np.float32), d["episode"].astype(int)


def episodes(X, y, ep):
    return [(X[ep == e], y[ep == e]) for e in np.unique(ep)]


def stream_eval(model, X, y, mean, std):
    with torch.no_grad():
        p, _ = model(torch.from_numpy((X - mean) / std)[None])
    return p[0].numpy()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--train", required=True)
    ap.add_argument("--test", required=True)
    ap.add_argument("--out", default="model/gru.pt")
    ap.add_argument("--hidden", type=int, default=32)
    ap.add_argument("--win", type=int, default=1200)
    ap.add_argument("--burn", type=int, default=100)
    ap.add_argument("--iters", type=int, default=1500)
    ap.add_argument("--batch", type=int, default=32)
    a = ap.parse_args()
    torch.manual_seed(0)
    rng = np.random.default_rng(0)

    X, y, ep = load(a.train)
    mean, std = X.mean(0), X.std(0) + 1e-6
    eps = [(e[0], e[1]) for e in episodes((X - mean) / std, y, ep) if len(e[0]) > a.win + 1]

    model = SocGRU(a.hidden)
    opt = torch.optim.Adam(model.parameters(), lr=3e-3)
    sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, a.iters)
    for it in range(a.iters):
        xb, yb = [], []
        for _ in range(a.batch):
            ex, ey = eps[rng.integers(len(eps))]
            s = rng.integers(0, len(ex) - a.win)
            xb.append(ex[s:s + a.win]); yb.append(ey[s:s + a.win])
        xb, yb = torch.from_numpy(np.stack(xb)), torch.from_numpy(np.stack(yb))
        p, _ = model(xb)
        loss = ((p[:, a.burn:] - yb[:, a.burn:]) ** 2).mean()
        opt.zero_grad(); loss.backward()
        nn.utils.clip_grad_norm_(model.parameters(), 1.0)
        opt.step(); sched.step()
        if it % 100 == 0:
            print(f"iter {it:5d}  rmse {loss.item() ** 0.5:.4f}")

    Xt, yt, ept = load(a.test)
    errs = []
    for ex, ey in episodes(Xt, yt, ept):
        p = stream_eval(model, ex, ey, mean, std)
        errs.append((p[a.burn:] - ey[a.burn:]))
    e = np.concatenate(errs)
    print(f"streaming test: RMSE {np.sqrt((e ** 2).mean()) * 100:.2f}%  MAE {np.abs(e).mean() * 100:.2f}%  "
          f"max {np.abs(e).max() * 100:.2f}%  (after {a.burn}-step burn-in)")
    torch.save({"state": model.state_dict(), "mean": mean, "std": std, "hidden": a.hidden}, a.out)
    print("saved", a.out)


if __name__ == "__main__":
    main()
