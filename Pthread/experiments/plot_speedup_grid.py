#!/usr/bin/env python3
"""Per-testcase speedup grid in the same layout as the team's MPI figure.

  python3 experiments/plot_speedup_grid.py [--results results] [--out results/figures]
                                           [--threads 2,4,6]

Speedup = mean pre-routing time (initial Z-shape + rerouting) of the same
program with 1 thread / mean with N threads.  public1-4 come from
exp_threads.csv, the ISPD08 cases from exp_ispd.csv (5 runs each).
"""
import argparse
import csv
import os
import statistics
from collections import defaultdict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

CASES = [("threads", "public1", "public1"), ("threads", "public2", "public2"),
         ("threads", "public3", "public3"), ("threads", "public4", "public4"),
         ("ispd", "newblue5", "ispd08_newblue5"), ("ispd", "newblue5_z16", "ispd08_newblue5_z16"),
         ("ispd", "newblue7", "ispd08_newblue7"), ("ispd", "newblue7_z16", "ispd08_newblue7_z16")]
SERIES = [("", "intra-net + speculative batching (default)", "#257de0"),
          (" --batch 0", "intra-net only (--batch 0)", "#f47230")]


REROUTE = ("reroute stage only (default config)", "#00b894")
MIN_REROUTE_MS = 1.0  # below this the case has (almost) nothing to reroute


def load(path, key="pre_ms"):
    g = defaultdict(list)
    with open(path) as f:
        for r in csv.DictReader(f):
            if r[key]:
                g[(r["case"], r["config"])].append(float(r[key]))
    return g


def write_csv(results, path):
    """Mean times and speedups (vs. 1 thread) of the initial stage, the reroute
    stage and the whole pre-routing (initial + reroute), for every thread count."""
    keys = {"initial": "initial_ms", "reroute": "reroute_ms", "total": "pre_ms"}
    data, hosts = {}, {}
    for name in ("threads", "ispd"):
        with open(os.path.join(results, f"exp_{name}.csv")) as f:
            for r in csv.DictReader(f):
                for st, k in keys.items():
                    if r[k]:
                        data.setdefault((name, r["case"], r["config"], st), []).append(float(r[k]))
                hosts[(name, r["case"])] = r["host"]
    fields = ["case", "config", "threads", "runs", "host",
              "initial_ms", "reroute_ms", "total_ms",
              "initial_speedup", "reroute_speedup", "total_speedup"]
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for exp, case, title in CASES:
            base = {st: statistics.mean(data[(exp, case, "-t 1", st)]) for st in keys}
            for cfg_name, suffix in (("default", ""), ("intra_only", " --batch 0")):
                for t in (1, 2, 3, 4, 5, 6, 8, 10, 12):
                    cfg = "-t 1" if t == 1 else f"-t {t}{suffix}"
                    if (exp, case, cfg, "total") not in data:
                        continue
                    row = {"case": title, "config": cfg_name, "threads": t,
                           "runs": len(data[(exp, case, cfg, "total")]), "host": hosts[(exp, case)]}
                    for st in keys:
                        m = statistics.mean(data[(exp, case, cfg, st)])
                        row[f"{st}_ms"] = round(m, 3)
                        # A case with (almost) nothing to reroute has no meaningful speedup.
                        ok = not (st == "reroute" and base[st] < MIN_REROUTE_MS)
                        row[f"{st}_speedup"] = round(base[st] / m, 3) if ok else ""
                    w.writerow(row)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--results", default="results")
    ap.add_argument("--out", default="results/figures")
    ap.add_argument("--threads", default="2,3,4,5,6,8,10,12")
    ap.add_argument("--cores", type=int, default=6, help="physical cores (SMT beyond this)")
    args = ap.parse_args()
    threads = [int(t) for t in args.threads.split(",")]
    data = {name: load(os.path.join(args.results, f"exp_{name}.csv")) for name in ("threads", "ispd")}
    rer = {name: load(os.path.join(args.results, f"exp_{name}.csv"), "reroute_ms")
           for name in ("threads", "ispd")}

    plt.rcParams.update({"font.family": "sans-serif", "font.size": 11,
                         "axes.spines.top": False, "axes.spines.right": False})
    fig, axes = plt.subplots(3, 3, figsize=(12, 11))
    rows = []
    for ax, (exp, case, title) in zip(axes.flat, CASES):
        g = data[exp]
        base = statistics.mean(g[(case, "-t 1")])
        top = 1.0
        for suffix, label, color in SERIES:
            sp = [base / statistics.mean(g[(case, f"-t {t}{suffix}")]) for t in threads]
            top = max(top, max(sp))
            ax.plot(threads, sp, "-o", color=color, lw=2.2, ms=7, label=label)
            rows.append((title, label, [round(x, 2) for x in sp]))
        # Speedup of the Z-shape reroute stage alone (default configuration).
        r = rer[exp]
        rbase = statistics.mean(r[(case, "-t 1")])
        if rbase >= MIN_REROUTE_MS:
            sp = [rbase / statistics.mean(r[(case, f"-t {t}")]) for t in threads]
            top = max(top, max(sp))
            ax.plot(threads, sp, ":s", color=REROUTE[1], lw=2.2, ms=6.5, label=REROUTE[0])
            rows.append((title, REROUTE[0], [round(x, 2) for x in sp]))
        else:
            ax.text(0.97, 0.06, f"no reroute (0 overflow after initial;\nreroute stage {rbase:.1f} ms)",
                    transform=ax.transAxes, ha="right", va="bottom", fontsize=9, color="#666666")
        ax.axhline(1.0, color="#888888", ls="--", lw=1.2)
        if threads[-1] > args.cores:
            # Beyond the physical cores the extra threads share cores (SMT).
            ax.axvspan(args.cores, threads[-1] + 0.5, color="#f2f2f2", zorder=0)
        ax.set_title(title, fontweight="bold")
        ax.set_xticks(threads)
        ax.set_xlim(threads[0] - 0.5, threads[-1] + 0.5)
        ax.set_ylim(0, top * 1.12)
        ax.grid(axis="y", color="#eeeeee")
        ax.set_axisbelow(True)
    for ax in axes.flat[len(CASES):]:
        ax.set_visible(False)
    fig.suptitle("Initial Z-shape + rerouting   |   Pthreads speedup", fontsize=18,
                 fontweight="bold", y=0.985)
    h, l = axes.flat[0].get_legend_handles_labels()
    fig.legend(h, l, loc="upper center", ncol=3, frameon=False, bbox_to_anchor=(0.5, 0.945))
    fig.supylabel("1-thread mean / N-thread mean (×)")
    smt = (f"   •   Shaded = beyond {args.cores} physical cores (SMT)"
           if threads[-1] > args.cores else "")
    fig.supxlabel("Threads   •   Dashed line = 1-thread performance" + smt)
    fig.tight_layout(rect=(0.01, 0.01, 1, 0.91))
    os.makedirs(args.out, exist_ok=True)
    for ext in ("pdf", "png"):
        fig.savefig(os.path.join(args.out, f"speedup_grid.{ext}"), dpi=200)
    write_csv(args.results, os.path.join(args.results, "speedup_stages.csv"))
    print("wrote", os.path.join(args.results, "speedup_stages.csv"))


if __name__ == "__main__":
    main()
