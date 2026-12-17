#!/usr/bin/env python3
"""Plot latency distributions written by `me_bench --latency-out`.

usage: plot_bench.py --scenario default=bench_results/latency_default.csv \
                     --scenario deep=bench_results/latency_deep.csv \
                     --outdir docs

Produces:
  latency_percentiles.png  latency vs percentile (log "nines" axis), one line per scenario
  latency_by_type.png      p50 / p95 / p99 per event type, one panel per scenario

Requires numpy + matplotlib (plotting only; the engine has no Python deps).
"""
from __future__ import annotations

import argparse
import csv
import os

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402

SERIES = ["#257de0", "#f47230", "#00b894"]  # validated categorical slots 1-3
TEXT = "#191919"
TEXT2 = "#666666"
GRID = "#e6e6e6"


def load(path: str) -> dict[str, np.ndarray]:
    by_kind: dict[str, list[int]] = {}
    with open(path) as f:
        for row in csv.DictReader(f):
            by_kind.setdefault(row["kind"], []).append(int(row["ns"]))
    out = {k: np.asarray(v, dtype=np.int64) for k, v in by_kind.items()}
    out["all"] = np.concatenate(list(out.values()))
    return out


def style(ax) -> None:
    for s in ("top", "right"):
        ax.spines[s].set_visible(False)
    for s in ("left", "bottom"):
        ax.spines[s].set_color(GRID)
    ax.tick_params(colors=TEXT2, labelsize=9)
    ax.grid(True, color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)


def plot_percentiles(scen: dict[str, dict[str, np.ndarray]], out: str) -> None:
    # x = -log10(1 - q): 0.5 -> 0.3, 0.9 -> 1, 0.99 -> 2, 0.999 -> 3
    qs = 1 - np.logspace(np.log10(0.5), -4, 300)
    x = -np.log10(1 - qs)
    fig, ax = plt.subplots(figsize=(8, 4.5), dpi=150)
    style(ax)
    for i, (name, data) in enumerate(scen.items()):
        y = np.quantile(data["all"], qs)
        ax.plot(x, y, color=SERIES[i], linewidth=2, label=name)
    ticks = [0.5, 0.9, 0.95, 0.99, 0.999, 0.9999]
    ax.set_xticks([-np.log10(1 - t) for t in ticks])
    ax.set_xticklabels(["p50", "p90", "p95", "p99", "p99.9", "p99.99"])
    ax.set_yscale("log")
    ax.set_ylabel("latency per event (ns, log scale)", color=TEXT2, fontsize=9)
    ax.set_title("Per-event latency distribution (1M events each)", color=TEXT, fontsize=11,
                 loc="left")
    ax.legend(frameon=False, fontsize=9, labelcolor=TEXT)
    fig.tight_layout()
    fig.savefig(out)
    plt.close(fig)


def plot_by_type(scen: dict[str, dict[str, np.ndarray]], out: str) -> None:
    kinds = ["limit", "market", "cancel"]
    pcts = [(50, "p50"), (95, "p95"), (99, "p99")]
    fig, axes = plt.subplots(1, len(scen), figsize=(8, 3.6), dpi=150, sharey=True)
    axes = np.atleast_1d(axes)
    width = 0.26
    for ax, (name, data) in zip(axes, scen.items()):
        style(ax)
        ax.grid(axis="x", visible=False)
        xs = np.arange(len(kinds))
        for j, (p, label) in enumerate(pcts):
            vals = [np.percentile(data[k], p) for k in kinds]
            ax.bar(xs + (j - 1) * width, vals, width - 0.03, color=SERIES[j], label=label)
        ax.set_xticks(xs)
        ax.set_xticklabels(kinds, color=TEXT)
        ax.set_title(name, color=TEXT, fontsize=10, loc="left")
    axes[0].set_ylabel("latency (ns)", color=TEXT2, fontsize=9)
    axes[-1].legend(frameon=False, fontsize=9, labelcolor=TEXT)
    fig.suptitle("Latency by event type", color=TEXT, fontsize=11, x=0.01, ha="left")
    fig.tight_layout()
    fig.savefig(out)
    plt.close(fig)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--scenario", action="append", required=True, help="name=path.csv")
    ap.add_argument("--outdir", default="docs")
    a = ap.parse_args()
    scen = {}
    for s in a.scenario:
        name, path = s.split("=", 1)
        scen[name] = load(path)
    os.makedirs(a.outdir, exist_ok=True)
    plot_percentiles(scen, os.path.join(a.outdir, "latency_percentiles.png"))
    plot_by_type(scen, os.path.join(a.outdir, "latency_by_type.png"))
    print(f"wrote plots to {a.outdir}/")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
