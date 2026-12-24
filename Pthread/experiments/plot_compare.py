#!/usr/bin/env python3
"""Compare the team's Pthreads / OpenMP / MPI results on the same 8 testcases.

  python3 experiments/plot_compare.py [--root .] [--out results/figures]

Inputs (all in the speedup_stages.csv layout, one row per case x threads, means of N runs):
  results/speedup_stages.csv   Pthreads (config=default)
  results/openmp_compute.csv   OpenMP   (omp_run/bench_omp.py on a compute node)
  results/mpi_compute.csv      MPI      (mpi_run: the teammate's benchmark_balance.py; threads = ranks)
Original sequential src_yang (initial + reroute, same compute nodes as Pthreads) comes
from results/exp_fullflow.csv and results/exp_ispdfull.csv (ORIG rows).

Writes compare_{total,initial,reroute}_speedup.{pdf,png}, compare_time.{pdf,png} and
results/compare_all.csv.
"""
import argparse
import csv
import os
import statistics
from collections import defaultdict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

CASES = ["public1", "public2", "public3", "public4", "ispd08_newblue5", "ispd08_newblue5_z16",
         "ispd08_newblue7", "ispd08_newblue7_z16"]
OMP_NAMES = {"ispd5": "ispd08_newblue5", "ispd5_16": "ispd08_newblue5_z16",
             "ispd7": "ispd08_newblue7", "ispd7_16": "ispd08_newblue7_z16"}
# (key, label, color, line style, marker)
VERSIONS = [("pthreads", "Pthreads", "#257de0", "-", "o"),
            ("openmp", "OpenMP", "#f47230", "-", "s"),
            ("mpi", "MPI", "#00a676", "-", "^")]
ORIG_COLOR = "#555555"


def read_version(path, config=None, rename=None):
    """{case: {threads: row}} from a speedup_stages-style CSV."""
    out = defaultdict(dict)
    with open(path, encoding="utf-8-sig") as f:
        for r in csv.DictReader(f):
            if config and r.get("config") != config:
                continue
            case = (rename or {}).get(r["case"], r["case"])
            out[case][int(r["threads"])] = r
    return out


def read_orig(root):
    """Mean initial+reroute of the original sequential src_yang per case."""
    g = defaultdict(list)
    for name in ("exp_fullflow.csv", "exp_ispdfull.csv"):
        path = os.path.join(root, "results", name)
        if not os.path.exists(path):
            continue
        with open(path) as f:
            for r in csv.DictReader(f):
                if r["config"] == "ORIG":
                    case = r["case"] if r["case"].startswith("public") else "ispd08_" + r["case"]
                    g[case].append(float(r["initial_ms"]) + float(r["reroute_ms"]))
    return {c: statistics.mean(v) for c, v in g.items()}


def val(row, key):
    return float(row[key]) if row and row.get(key) not in (None, "") else None


def setup_grid():
    plt.rcParams.update({"font.family": "sans-serif", "font.size": 11,
                         "axes.spines.top": False, "axes.spines.right": False})
    fig, axes = plt.subplots(3, 3, figsize=(12, 11))
    for ax in axes.flat[len(CASES):]:
        ax.set_visible(False)
    return fig, axes


def finish(fig, axes, title, ylabel, xlabel, out, name):
    fig.suptitle(title, fontsize=17, fontweight="bold", y=0.985)
    h, l = [], []
    for ax in axes.flat:
        for hh, ll in zip(*ax.get_legend_handles_labels()):
            if ll not in l:
                h.append(hh)
                l.append(ll)
    fig.legend(h, l, loc="upper center", ncol=len(l), frameon=False, bbox_to_anchor=(0.5, 0.945))
    fig.supylabel(ylabel)
    fig.supxlabel(xlabel)
    fig.tight_layout(rect=(0.01, 0.01, 1, 0.91))
    for ext in ("pdf", "png"):
        fig.savefig(os.path.join(out, f"{name}.{ext}"), dpi=200)
    plt.close(fig)
    print("wrote", os.path.join(out, name + ".png"))


def plot_speedup(data, stage, out):
    fig, axes = setup_grid()
    for ax, case in zip(axes.flat, CASES):
        top, drawn = 1.0, False
        for key, label, color, ls, mk in VERSIONS:
            rows = data[key].get(case, {})
            pts = [(t, val(r, f"{stage}_speedup")) for t, r in sorted(rows.items())]
            pts = [(t, s) for t, s in pts if s is not None]
            if not pts:
                continue
            drawn = True
            ts, sp = zip(*pts)
            top = max(top, max(sp))
            ax.plot(ts, sp, ls, marker=mk, color=color, lw=2.2, ms=6.5, label=label)
        if not drawn:
            ax.text(0.5, 0.5, "no reroute\n(0 overflow after initial)", transform=ax.transAxes,
                    ha="center", va="center", fontsize=10, color="#666666")
        ax.axhline(1.0, color="#888888", ls=":", lw=1.2)
        ax.axvspan(6, 12.5, color="#f2f2f2", zorder=0)
        ax.set_title(case, fontweight="bold")
        ax.set_xticks([1, 2, 3, 4, 5, 6, 8, 10, 12])
        ax.set_xlim(0.5, 12.5)
        ax.set_ylim(0, top * 1.12)
        ax.grid(axis="y", color="#eeeeee")
        ax.set_axisbelow(True)
    names = {"total": "Initial Z-shape + rerouting", "initial": "Initial Z-shape stage",
             "reroute": "Z-shape rerouting stage"}
    finish(fig, axes, f"{names[stage]}   |   speedup vs. own 1 thread / 1 rank",
           "own 1-thread mean / N-thread mean (×)",
           "Threads / ranks   •   Dotted line = 1×   •   Shaded = beyond 6 physical cores",
           out, f"compare_{stage}_speedup")


def plot_time(data, orig, out):
    fig, axes = setup_grid()
    for ax, case in zip(axes.flat, CASES):
        for key, label, color, ls, mk in VERSIONS:
            rows = data[key].get(case, {})
            pts = [(t, val(r, "total_ms")) for t, r in sorted(rows.items())]
            pts = [(t, v) for t, v in pts if v is not None]
            if pts:
                ts, v = zip(*pts)
                ax.plot(ts, v, ls, marker=mk, color=color, lw=2.2, ms=6.5, label=label)
        if case in orig:
            ax.axhline(orig[case], color=ORIG_COLOR, ls=":", lw=1.6,
                       label="original src_yang, sequential (compute node)")
        ax.axvspan(6, 12.5, color="#f2f2f2", zorder=0)
        ax.set_yscale("log")
        ax.set_title(case, fontweight="bold")
        ax.set_xticks([1, 2, 3, 4, 5, 6, 8, 10, 12])
        ax.set_xlim(0.5, 12.5)
        ax.grid(axis="y", which="both", color="#eeeeee")
        ax.set_axisbelow(True)
    finish(fig, axes, "Initial Z-shape + rerouting   |   wall time (lower is better)",
           "mean time (ms, log scale)",
           "Threads / ranks   •   Shaded = beyond 6 physical cores", out, "compare_time")


def write_csv(data, orig, path):
    fields = ["case", "version", "threads", "runs", "host", "initial_ms", "reroute_ms", "total_ms",
              "initial_speedup", "reroute_speedup", "total_speedup", "speedup_vs_original"]
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for case in CASES:
            for key, *_ in VERSIONS:
                for t, r in sorted(data[key].get(case, {}).items()):
                    row = {k: r.get(k, "") for k in fields if k in r}
                    row.update(case=case, version=key, threads=t)
                    tot = val(r, "total_ms")
                    row["speedup_vs_original"] = (round(orig[case] / tot, 3)
                                                  if case in orig and tot else "")
                    w.writerow(row)
    print("wrote", path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=".")
    ap.add_argument("--out", default="results/figures")
    ap.add_argument("--openmp", default="results/openmp_compute.csv")
    ap.add_argument("--mpi", default="results/mpi_compute.csv")
    args = ap.parse_args()
    data = {
        "pthreads": read_version(os.path.join(args.root, "results", "speedup_stages.csv"), "default"),
        "openmp": read_version(os.path.join(args.root, args.openmp), rename=OMP_NAMES),
        "mpi": read_version(os.path.join(args.root, args.mpi)),
    }
    orig = read_orig(args.root)
    os.makedirs(args.out, exist_ok=True)
    for stage in ("total", "initial", "reroute"):
        plot_speedup(data, stage, args.out)
    plot_time(data, orig, args.out)
    write_csv(data, orig, os.path.join(args.root, "results", "compare_all.csv"))


if __name__ == "__main__":
    main()
