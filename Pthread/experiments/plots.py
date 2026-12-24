#!/usr/bin/env python3
"""Figures and tables for the report from results/exp_*.csv (needs matplotlib).

  python3 experiments/plots.py [--results results] [--out report/figures]

Every value is the median over the repeats of one configuration.
"""
import argparse
import csv
import os
import statistics
from collections import defaultdict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

_savefig = matplotlib.figure.Figure.savefig


def _save_both(self, fname, *a, **k):
    _savefig(self, fname, *a, **k)
    if str(fname).endswith(".pdf"):
        _savefig(self, str(fname)[:-4] + ".png", *a, dpi=200, **k)


matplotlib.figure.Figure.savefig = _save_both

# Reference categorical palette (light mode), fixed order.
C = ["#257de0", "#f47230", "#00b894", "#f2a600", "#ee7fac", "#008a17"]
TEXT = "#191919"
TEXT2 = "#666666"
GRID = "#e6e6e6"

plt.rcParams.update({
    "font.family": "serif",
    "font.serif": ["Times New Roman", "Times", "Nimbus Roman", "DejaVu Serif"],
    "font.size": 8,
    "axes.titlesize": 8,
    "axes.labelsize": 8,
    "xtick.labelsize": 7,
    "ytick.labelsize": 7,
    "legend.fontsize": 7,
    "axes.edgecolor": TEXT2,
    "axes.labelcolor": TEXT,
    "xtick.color": TEXT2,
    "ytick.color": TEXT2,
    "axes.spines.top": False,
    "axes.spines.right": False,
    "axes.grid": True,
    "grid.color": GRID,
    "grid.linewidth": 0.6,
    "lines.linewidth": 1.4,
    "lines.markersize": 4.5,
    "pdf.fonttype": 42,
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.02,
})
COL_W = 3.33  # inches, one ACM column


def load(results, name):
    path = os.path.join(results, f"exp_{name}.csv")
    if not os.path.exists(path):
        return None
    groups = defaultdict(list)
    with open(path) as f:
        for row in csv.DictReader(f):
            groups[(row["case"], row["config"])].append(row)
    return groups


def med(rows, key):
    vals = [float(r[key]) for r in rows if r.get(key) not in ("", None)]
    return statistics.median(vals) if vals else float("nan")


def first(rows, key):
    return rows[0].get(key, "") if rows else ""


def direct_labels(ax, items, min_gap_pt=9.0):
    """End-of-line labels pushed apart vertically so they never overlap.
    items: list of (x, y, text) in data coordinates."""
    if not items:
        return
    fig = ax.figure
    fig.canvas.draw()
    to_disp = ax.transData.transform
    pts = sorted(((to_disp((x, y))[1], x, y, t) for x, y, t in items))
    gap = min_gap_pt * fig.dpi / 72.0
    placed = []
    for yd, x, y, t in pts:
        if placed and yd - placed[-1][0] < gap:
            yd = placed[-1][0] + gap
        placed.append((yd, x, y, t))
    for yd, x, y, t in placed:
        ydisp = to_disp((x, y))[1]
        ax.annotate(t, (x, y), xytext=(4, (yd - ydisp) * 72.0 / fig.dpi), textcoords="offset points",
                    va="center", ha="left", fontsize=7, color=TEXT)


def label_end(ax, x, y, text, color, dx=4, dy=0):
    ax.annotate(text, (x, y), xytext=(dx, dy), textcoords="offset points", va="center",
                ha="left", fontsize=7, color=TEXT)
    ax.plot([], [], color=color)


def fig_threads(g, out, tables):
    cases = ["public2", "public3", "public4"]
    threads = [1, 2, 3, 4, 5, 6, 8, 10, 12]
    fig, axes = plt.subplots(1, 2, figsize=(COL_W * 2, 2.1), sharey=True)
    ends_by_ax = []
    for ax, mode, title in ((axes[0], "full", "(a) intra-net + speculative batching (default)"),
                            (axes[1], "intra", "(b) without speculative batching (--batch 0)")):
        ends = []
        for i, case in enumerate(cases):
            base = med(g[(case, "-t 1")], "pre_ms")
            xs, ys = [], []
            for t in threads:
                cfg = f"-t {t}" if (mode == "full" or t == 1) else f"-t {t} --batch 0"
                if (case, cfg) in g:
                    xs.append(t)
                    ys.append(base / med(g[(case, cfg)], "pre_ms"))
            ax.plot(xs, ys, marker="o", color=C[i], label=case)
            ends.append((xs[-1], ys[-1], case))
        ax.axhline(1.0, color=TEXT2, linewidth=0.8, linestyle=":")
        ax.set_title(title, loc="left", color=TEXT)
        ax.set_xlabel("threads")
        ax.set_xticks(threads)
        ax.set_xlim(0.5, 14.5)
        ends_by_ax.append((ax, ends))
    for ax, ends in ends_by_ax:
        direct_labels(ax, ends)
    axes[0].set_ylabel("speedup of pre-routing\nvs. 1 thread")
    axes[0].legend(loc="upper left", frameon=False)
    fig.savefig(os.path.join(out, "threads.pdf"))
    plt.close(fig)

    # Table: times (ms) of the public cases.
    rows = []
    for case in ["public1", "public2", "public3", "public4"]:
        r = {"case": case}
        for cfg in ["--seq", "-t 1", "-t 2", "-t 4", "-t 6", "-t 12", "-t 6 --batch 0"]:
            r[cfg] = med(g[(case, cfg)], "pre_ms") if (case, cfg) in g else float("nan")
        rows.append(r)
    tables["threads"] = rows


def fig_netlen(g, out, tables):
    Ls = [2, 4, 8, 16, 32, 64, 128, 256]
    fig, axes = plt.subplots(1, 2, figsize=(COL_W * 2, 2.1))
    ax = axes[0]
    series = [("-t 6", "6 threads", C[0], "-"), ("-t 12", "12 threads", C[1], "-"),
              ("-t 6 --batch 0", "6 threads, no speculation", C[0], "--"),
              ("-t 12 --batch 0", "12 threads, no speculation", C[1], "--")]
    for cfg, name, color, ls in series:
        xs, ys = [], []
        for L in Ls:
            case = f"L{L}"
            if (case, cfg) in g and (case, "-t 1") in g:
                xs.append(L)
                ys.append(med(g[(case, "-t 1")], "pre_ms") / med(g[(case, cfg)], "pre_ms"))
        ax.plot(xs, ys, marker="o", color=color, linestyle=ls, label=name)
    ax.axhline(1.0, color=TEXT2, linewidth=0.8, linestyle=":")
    ax.set_xscale("log", base=2)
    ax.set_xticks(Ls)
    ax.set_xticklabels([str(L) for L in Ls])
    ax.set_xlabel("net bounding-box side L (sides uniform in [L/2, L])")
    ax.set_ylabel("speedup of pre-routing vs. 1 thread")
    ax.set_title("(a) speedup by net size", loc="left")
    ax.legend(frameon=False, loc="upper left")

    ax = axes[1]
    for i, t in enumerate([1, 2, 4, 6, 8, 12]):
        if t not in (1, 6, 12):
            continue
        xs, ys = [], []
        for L in Ls:
            case = f"L{L}"
            cfg = f"-t {t}"
            if (case, cfg) in g:
                n = int(first(g[(case, cfg)], "spec_nets") or 0)
                xs.append(L)
                ys.append(med(g[(case, cfg)], "pre_ms"))
        color = {1: TEXT2, 6: C[0], 12: C[1]}[t]
        ax.plot(xs, ys, marker="o", color=color, label=f"{t} thread" + ("s" if t > 1 else ""))
    ax.set_xscale("log", base=2)
    ax.set_xticks(Ls)
    ax.set_xticklabels([str(L) for L in Ls])
    ax.set_xlabel("net bounding-box side L")
    ax.set_ylabel("pre-routing time (ms)")
    ax.set_title("(b) absolute time (workload sized to ~constant work)", loc="left")
    ax.legend(frameon=False)
    fig.savefig(os.path.join(out, "netlen.pdf"))
    plt.close(fig)

    rows = []
    for L in Ls:
        case = f"L{L}"
        if (case, "-t 1") not in g:
            continue
        r = {"case": case, "t1": med(g[(case, "-t 1")], "pre_ms")}
        for cfg in ["-t 2", "-t 4", "-t 6", "-t 12", "-t 6 --batch 0", "-t 12 --batch 0"]:
            r[cfg] = med(g[(case, cfg)], "pre_ms") if (case, cfg) in g else float("nan")
        rows.append(r)
    tables["netlen"] = rows


def bar_configs(g, out, fname, cases, configs, labels, title_fmt, base_cfg):
    fig, axes = plt.subplots(1, len(cases), figsize=(COL_W * 2, 0.28 * len(configs) + 0.6),
                             sharey=True)
    if len(cases) == 1:
        axes = [axes]
    for ax, case in zip(axes, cases):
        base = med(g[(case, base_cfg)], "pre_ms")
        vals = [med(g[(case, c)], "pre_ms") if (case, c) in g else float("nan") for c in configs]
        ys = list(range(len(configs)))[::-1]
        ax.barh(ys, vals, height=0.62, color=C[0], edgecolor="white", linewidth=1.0)
        ax.axvline(base, color=TEXT2, linestyle=":", linewidth=0.8)
        for y, v in zip(ys, vals):
            ax.annotate(f"{v:.0f}", (v, y), xytext=(3, 0), textcoords="offset points",
                        va="center", fontsize=6.5, color=TEXT)
        ax.set_yticks(ys)
        ax.set_yticklabels(labels)
        ax.set_title(title_fmt.format(case=case), loc="left")
        ax.set_xlabel("pre-routing time (ms)")
        ax.grid(axis="y", visible=False)
        ax.set_xlim(0, max(v for v in vals if v == v) * 1.18)
    fig.savefig(os.path.join(out, fname))
    plt.close(fig)


def fig_sched(g, out, tables):
    configs = ["-t 1 --batch 0", "-t 6 --batch 0 --sched static", "-t 6 --batch 0 --sched cyclic",
               "-t 6 --batch 0 --sched dynamic --chunk 1", "-t 6 --batch 0 --sched dynamic --chunk 4",
               "-t 6 --batch 0 --sched dynamic --chunk 16", "-t 6 --batch 0 --sched dynamic --chunk 64",
               "-t 6 --batch 0 --pin", "-t 6 --batch 0 --sync barrier"]
    labels = ["1 thread", "static", "cyclic", "dynamic, chunk 1", "dynamic, chunk 4",
              "dynamic, chunk 16", "dynamic, chunk 64", "static + pinned", "static, pthread_barrier"]
    cases = [c for c in ("public4", "L64", "L16") if (c, configs[0]) in g]
    bar_configs(g, out, "sched.pdf", cases, configs, labels, "{case}", "-t 1 --batch 0")
    rows = []
    for c, lab in zip(configs + ["-t 6 --sync barrier"], labels + ["default + pthread_barrier"]):
        r = {"config": lab}
        for case in cases:
            r[case] = med(g[(case, c)], "pre_ms") if (case, c) in g else float("nan")
        rows.append(r)
    tables["sched"] = (cases, rows)


def fig_grain_batch(gg, gb, out, tables):
    fig, axes = plt.subplots(1, 2, figsize=(COL_W * 2, 2.0))
    if gg:
        ax = axes[0]
        grains = [64, 256, 512, 1024, 2048, 4096, 16384]
        for i, case in enumerate(c for c in ("public4", "L32") if (c, "-t 1") in gg):
            base = med(gg[(case, "-t 1")], "pre_ms")
            ys = [base / med(gg[(case, f"-t 6 --grain {x}")], "pre_ms") for x in grains]
            ax.plot(grains, ys, marker="o", color=C[i], label=case)
            off = med(gg[(case, "-t 6 --grain 1000000000")], "pre_ms")
            ax.axhline(base / off, color=C[i], linestyle=":", linewidth=0.9)
        ax.set_xscale("log", base=2)
        ax.set_xticks(grains)
        ax.set_xticklabels([str(x) for x in grains], rotation=0)
        ax.set_xlabel("grain (edge evaluations per thread)")
        ax.set_ylabel("speedup vs. 1 thread (6 threads)")
        ax.set_title("(a) grain; dotted: intra-net disabled", loc="left")
        ax.legend(frameon=False, loc="lower left")
    if gb:
        ax = axes[1]
        batches = [2, 4, 8, 16, 32, 64, 128, 256, 1024]
        ends = []
        for i, case in enumerate(c for c in ("public3", "public4", "L8") if (c, "-t 1") in gb):
            base = med(gb[(case, "-t 1")], "pre_ms")
            ys = [base / med(gb[(case, f"-t 6 --batch {b}")], "pre_ms") for b in batches]
            ax.plot(batches, ys, marker="o", color=C[i], label=case)
            ends.append((batches[-1], ys[-1], case))
            b0 = base / med(gb[(case, "-t 6 --batch 0")], "pre_ms")
            ax.axhline(b0, color=C[i], linestyle=":", linewidth=0.9)
        ax.set_xscale("log", base=2)
        ax.set_xticks(batches)
        ax.set_xticklabels([str(b) for b in batches])
        ax.set_xlabel("speculative window size (nets)")
        ax.set_title("(b) window size; dotted: no speculation", loc="left")
        ax.set_xlim(1.5, 4096)
        direct_labels(ax, ends)
        rows = []
        for case in ("public3", "public4", "L8"):
            if (case, "-t 1") not in gb:
                continue
            for b in batches:
                rr = gb[(case, f"-t 6 --batch {b}")]
                n = float(first(rr, "spec_nets") or 0)
                rows.append({"case": case, "batch": b, "pre": med(rr, "pre_ms"),
                             "conflict": float(first(rr, "spec_conflicts") or 0) / n if n else 0,
                             "changed": float(first(rr, "spec_changed") or 0) / n if n else 0})
        tables["batch"] = rows
    fig.savefig(os.path.join(out, "grain_batch.pdf"))
    plt.close(fig)


def fig_density_grid(gd, gs, out, tables):
    fig, axes = plt.subplots(1, 2, figsize=(COL_W * 2, 2.0))
    if gd:
        ax = axes[0]
        ds = [d for d in (0.25, 0.5, 0.75, 1.0, 1.5, 2.0)
              if all((f"d{d}", c) in gd for c in ("-t 1", "-t 6", "-t 6 --batch 0", "-t 12"))]
        for cfg, name, color, ls in (("-t 6", "6 threads", C[0], "-"), ("-t 12", "12 threads", C[1], "-"),
                                     ("-t 6 --batch 0", "6 threads, no speculation", C[0], "--")):
            ys = [med(gd[(f"d{d}", "-t 1")], "pre_ms") / med(gd[(f"d{d}", cfg)], "pre_ms") for d in ds]
            ax.plot(ds, ys, marker="o", color=color, linestyle=ls, label=name)
        ax.set_xlabel("congestion density (avg. demand / capacity)")
        ax.set_ylabel("speedup vs. 1 thread")
        ax.set_title("(a) congestion density", loc="left")
        ax.legend(frameon=False)
        rows = []
        for d in ds:
            r1 = gd[(f"d{d}", "-t 1")]
            r6 = gd[(f"d{d}", "-t 6")]
            n = float(first(r6, "spec_nets") or 0)
            rows.append({"case": f"d{d}", "t1": med(r1, "pre_ms"), "t6": med(r6, "pre_ms"),
                         "t6intra": med(gd[(f"d{d}", "-t 6 --batch 0")], "pre_ms"),
                         "t12": med(gd[(f"d{d}", "-t 12")], "pre_ms"),
                         "init": med(r1, "initial_ms"), "rer": med(r1, "reroute_ms"),
                         "conflict": float(first(r6, "spec_conflicts") or 0) / n if n else 0,
                         "overflow": first(r1, "overflow_sum")})
        tables["density"] = rows
    if gs:
        ax = axes[1]
        gsz = [x for x in (128, 256, 512, 1024)
               if all((f"g{x}", f"-t {t}") in gs for t in (1, 2, 4, 6, 12))]
        for i, t in enumerate([2, 4, 6, 12]):
            ys = [med(gs[(f"g{s}", "-t 1")], "pre_ms") / med(gs[(f"g{s}", f"-t {t}")], "pre_ms")
                  for s in gsz]
            ax.plot(gsz, ys, marker="o", color=C[i], label=f"{t} threads")
        ax.set_xscale("log", base=2)
        ax.set_xticks(gsz)
        ax.set_xticklabels([f"{s}x{s}" for s in gsz])
        ax.set_xlabel("grid (nets = cells / 4)")
        ax.set_title("(b) problem size", loc="left")
        ax.legend(frameon=False, ncol=2)
        rows = []
        for s in gsz:
            rows.append({"case": f"g{s}", "t1": med(gs[(f"g{s}", "-t 1")], "pre_ms"),
                         "t6": med(gs[(f"g{s}", "-t 6")], "pre_ms"),
                         "t12": med(gs[(f"g{s}", "-t 12")], "pre_ms")})
        tables["gridsize"] = rows
    fig.savefig(os.path.join(out, "density_grid.pdf"))
    plt.close(fig)


def fig_spin(g, out, tables):
    """Idle workers spinning without bound vs. sleeping after 20000 pauses."""
    cases = [c for c in ("public4", "public3", "L16", "L8", "L64") if (c, "-t 1") in g]
    groups = [("6", ""), ("6", " --batch 0"), ("12", ""), ("12", " --batch 0")]
    glabels = ["6 thr.", "6 thr.\nno spec.", "12 thr.", "12 thr.\nno spec."]
    show = [c for c in ("public4", "L16") if c in cases]
    fig, axes = plt.subplots(1, len(show), figsize=(COL_W * 2, 1.9), sharey=False)
    if len(show) == 1:
        axes = [axes]
    for ax, case in zip(axes, show):
        base = med(g[(case, "-t 1")], "pre_ms")
        w = 0.36
        for j, (sp, color, name) in enumerate(((-1, C[1], "spin until stage ends"),
                                                (20000, C[0], "sleep after 20000 pauses (default)"))):
            xs = [i + (j - 0.5) * w for i in range(len(groups))]
            vals = [med(g[(case, f"-t {t}{b} --active-spin {sp}")], "pre_ms") for t, b in groups]
            ax.bar(xs, vals, width=w * 0.92, color=color, label=name, edgecolor="white", linewidth=1.0)
            for x, v in zip(xs, vals):
                ax.annotate(f"{v:.0f}", (x, v), xytext=(0, 2), textcoords="offset points",
                            ha="center", va="bottom", fontsize=6.5, color=TEXT)
        ax.axhline(base, color=TEXT2, linestyle=":", linewidth=0.9)
        ax.annotate("1 thread", (len(groups) - 0.5, base), xytext=(0, 2), textcoords="offset points",
                    ha="right", va="bottom", fontsize=6.5, color=TEXT2)
        ax.set_xticks(range(len(groups)))
        ax.set_xticklabels(glabels)
        ax.grid(axis="x", visible=False)
        ax.set_title(case, loc="left")
        ax.set_ylabel("pre-routing time (ms)")
    axes[0].legend(frameon=False, loc="upper left", fontsize=6.5)
    fig.savefig(os.path.join(out, "spin.pdf"))
    plt.close(fig)
    rows = []
    for case in cases:
        r = {"case": case, "t1": med(g[(case, "-t 1")], "pre_ms")}
        for t, b in groups:
            for sp in (-1, 2000, 20000, 200000):
                r[f"t{t}{b} spin{sp}"] = med(g[(case, f"-t {t}{b} --active-spin {sp}")], "pre_ms")
        rows.append(r)
    tables["activespin"] = rows


def table_fullflow(g, tables):
    rows = []
    for case in ("public2", "public3", "public4"):
        r = {"case": case}
        for cfg in ("ORIG", "-t 1", "-t 6", "-t 12"):
            rr = g.get((case, cfg))
            r[cfg] = {k: med(rr, k) for k in ("initial_ms", "reroute_ms", "routing_ms", "total_ms")} if rr else None
        rows.append(r)
    tables["fullflow"] = rows


def breakdown(g, tables):
    rows = []
    for case in ("public2", "public3", "public4"):
        for cfg in ("-t 1", "-t 6", "-t 6 --batch 0"):
            rr = g.get((case, cfg))
            if not rr:
                continue
            rows.append({"case": case, "config": cfg, "pre": med(rr, "pre_ms"),
                         "initial": med(rr, "initial_ms"), "reroute": med(rr, "reroute_ms"),
                         "zeval": med(rr, "zeval_ms"), "intra_par": med(rr, "intra_par_ms"),
                         "phase1": med(rr, "phase1_ms"), "phase2": med(rr, "phase2_ms"),
                         "big": med(rr, "bignet_ms"),
                         "spec_nets": first(rr, "spec_nets"), "conf": first(rr, "spec_conflicts"),
                         "changed": first(rr, "spec_changed"), "par_nets": first(rr, "intra_par_nets")})
    tables["breakdown"] = rows


# --profile categories, stacking order (left to right) and figure labels.
PROF_CATS = [
    ("eval", "Z-candidate evaluation", C[0]),
    ("sync", "sync wait (dispatch + join)", C[1]),
    ("verify", "validate (bbox stamps)", C[2]),
    ("recompute", "recompute conflicts", C[3]),
    ("commit", "commit (rip-up, usage update)", C[4]),
    ("scan_nets", "find overflow nets", C[5]),
    ("scan_edges", "find overflow edges", "#6a4ce2"),
    ("other", "other (sort, windows)", "#b4b4b4"),
]


def fig_breakdown(g, out, tables):
    """Main-thread time per category, initial vs. reroute stage, 1 vs. 6 threads."""
    cases = [c for c in ("public4", "newblue7") if (c, "-t 1 --profile") in g]
    cfgs = [("-t 1 --profile", "1 thread"), ("-t 6 --profile", "6 threads"),
            ("-t 6 --batch 0 --profile", "6 thr., no spec.")]
    rows_tab = []
    fig, axes = plt.subplots(1, len(cases), figsize=(2 * COL_W, 2.35), squeeze=False)
    for ax, case in zip(axes[0], cases):
        labels, y = [], 0
        ys = []
        for st in ("initial", "reroute"):
            for cfg, lab in cfgs:
                rr = g.get((case, cfg))
                if not rr:
                    continue
                vals = {k: med(rr, f"{st}_{k}") for k, _, _ in PROF_CATS}
                total = med(rr, f"{st}_total")
                left = 0.0
                for k, _, col in PROF_CATS:
                    v = vals[k]
                    ax.barh(y, v, left=left, height=0.72, color=col, edgecolor="white", linewidth=0.8)
                    if v >= 0.085 * ax_max_guess(g, case):
                        ax.text(left + v / 2, y, f"{v:.0f}", ha="center", va="center",
                                fontsize=6, color=TEXT)
                    left += v
                ax.text(left, y, f" {total:.0f} ms", ha="left", va="center", fontsize=6.5, color=TEXT)
                labels.append(f"{st} · {lab}")
                ys.append(y)
                row = {"case": case, "stage": st, "config": cfg, "total": round(total, 1)}
                row.update({k: round(v, 1) for k, v in vals.items()})
                for k in ("nets", "spec_nets", "conflicts", "big_nets"):
                    row[k] = first(rr, f"{st}_{k}")
                rows_tab.append(row)
                y += 1
            y += 0.5
        ax.set_yticks(ys)
        ax.set_yticklabels(labels)
        ax.invert_yaxis()
        ax.set_xlabel("main-thread time (ms)")
        ax.set_title(case)
        ax.grid(axis="y", visible=False)
        ax.set_xlim(0, ax_max_guess(g, case) * 1.16)
        ax.set_axisbelow(True)
    handles = [plt.Rectangle((0, 0), 1, 1, color=col) for _, _, col in PROF_CATS]
    fig.legend(handles, [lab for _, lab, _ in PROF_CATS], loc="lower center", ncol=4,
               frameon=False, bbox_to_anchor=(0.5, -0.13), handlelength=1.0, columnspacing=1.2)
    fig.tight_layout()
    fig.savefig(os.path.join(out, "breakdown.pdf"))
    plt.close(fig)
    tables["profile_breakdown"] = rows_tab


def ax_max_guess(g, case):
    m = 0.0
    for (c, cfg), rr in g.items():
        if c == case and "--profile" in cfg:
            m = max(m, med(rr, "initial_total"), med(rr, "reroute_total"))
    return m


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--results", default="results")
    ap.add_argument("--out", default="results/figures")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    tables = {}
    g = load(args.results, "threads")
    if g:
        fig_threads(g, args.out, tables)
        breakdown(g, tables)
    g = load(args.results, "netlen")
    if g:
        fig_netlen(g, args.out, tables)
    g = load(args.results, "sched")
    if g:
        fig_sched(g, args.out, tables)
    gg, gb = load(args.results, "grain"), load(args.results, "batch")
    if gg or gb:
        fig_grain_batch(gg, gb, args.out, tables)
    gd, gs = load(args.results, "density"), load(args.results, "gridsize")
    if gd or gs:
        fig_density_grid(gd, gs, args.out, tables)
    g = load(args.results, "fullflow")
    if g:
        table_fullflow(g, tables)
    g = load(args.results, "activespin")
    if g:
        fig_spin(g, args.out, tables)
    g = load(args.results, "breakdown")
    if g:
        fig_breakdown(g, args.out, tables)

    # Dump the tables as plain text for writing the report.
    with open(os.path.join(args.results, "summary.txt"), "w") as f:
        for name, val in tables.items():
            f.write(f"== {name}\n")
            if isinstance(val, tuple):
                f.write(f"cases {val[0]}\n")
                val = val[1]
            for row in val:
                f.write(repr(row) + "\n")
    print("figures in", args.out, "; tables in", os.path.join(args.results, "summary.txt"))


if __name__ == "__main__":
    main()
