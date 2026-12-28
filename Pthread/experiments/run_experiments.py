#!/usr/bin/env python3
"""Performance experiments for the pthread pre-router (run on a compute node).

  python3 experiments/run_experiments.py threads netlen ... [--repeat N]

Each experiment writes results/exp_<name>.csv with one row per run.  Inputs
for synthetic cases are generated into node-local temporary storage with fixed
seeds (tools/gen_synth.py).  Performance runs use --pre-only --no-output, i.e.
they time the pre-routing stage (initial Z-shape routing + 4 Z-shape reroute
rounds), which is what the project parallelizes.  For every case all
configurations must give the same route/usage checksum; mismatches are reported.
"""
import argparse
import filecmp
import csv
import os
import re
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # Pthread/
REPO = os.path.dirname(ROOT)  # repository root: src_origin, testcase, bin/serial
PAR = os.path.join(ROOT, "bin", "hw4_pthread")
ORIG = os.path.join(REPO, "bin", "serial")
GEN = os.path.join(ROOT, "tools", "gen_synth.py")
PUBLIC = {f"public{i}": os.path.join(REPO, "testcase", f"public{i}.txt") for i in range(1, 5)}
# 2-pin nets extracted from the ISPD 2008 global-routing benchmarks (testcase/ispd08_*.txt).
ISPD = {c: os.path.join(REPO, "testcase", f"ispd08_{c}.txt")
        for c in ("newblue5_z16", "newblue7_z16", "newblue5", "newblue7")}

PATTERNS = {
    "parse_ms": r"Parsing and grid initialization: ([\d.]+) ms",
    "initial_ms": r"Initial Z-shape routing: ([\d.]+) ms",
    "reroute_ms": r"Z-shape routing total: ([\d.]+) ms",
    "pre_ms": r"Pre-routing total \(initial \+ Z-shape reroute\): ([\d.]+) ms",
    "routing_ms": r"Routing total \(includes stage totals\): ([\d.]+) ms",
    "total_ms": r"Total execution: ([\d.]+) ms",
    "zeval_ms": r"\[Z-eval\] nets=\d+ candidates=\d+ time=([\d.]+) ms",
    "intra_par_nets": r"parallel nets=(\d+)",
    "intra_par_ms": r"parallel part=([\d.]+) ms",
    "avg_team": r"avg team=([\d.]+)",
    "spec_windows": r"\[Speculative\] windows=(\d+)",
    "spec_nets": r"\[Speculative\] windows=\d+ nets=(\d+)",
    "spec_conflicts": r"conflicts=(\d+)",
    "spec_changed": r"changed=(\d+)",
    "phase1_ms": r"phase1\(par\)=([\d.]+) ms",
    "phase2_ms": r"phase2\(commit\)=([\d.]+) ms",
    "bignet_ms": r"big nets=([\d.]+) ms",
    "overflow_edges": r"\[Pre-routing\] overflow edges=(\d+)",
    "overflow_sum": r"overflow sum=(\d+)",
    "wirelength": r"\[Pre-routing\] overflow edges=\d+ overflow sum=\d+ wirelength=(\d+)",
    "checksum": r"\[Checksum\] (0x[0-9a-f]+)",
}
# --profile: exclusive breakdown of the main thread's time per Z-shape stage.
PROF_STAGES = ("initial", "reroute")
PROF_KEYS = ("total", "other", "eval", "sync", "verify", "recompute", "commit", "scan_edges",
             "scan_nets", "nets", "spec_nets", "conflicts", "big_nets", "scan_imb_time", "scan_imb_work")
for _st in PROF_STAGES:
    for _k in PROF_KEYS:
        PATTERNS[f"{_st}_{_k}"] = rf"\[Profile\] stage={_st} .*?\b{_k}=([\d.]+)"
FIELDS = ["experiment", "case", "config", "threads", "mode", "repeat", "host"] + list(PATTERNS)


def syn(grid, nets, lmin, lmax, density, seed, dist="uniform", alpha=2.0, straight=0.0):
    return ["--grid", str(grid[0]), str(grid[1]), "--nets", str(nets), "--len", str(lmin), str(lmax),
            "--dist", dist, "--alpha", str(alpha), "--straight", str(straight),
            "--density", str(density), "--seed", str(seed)]


def netlen_case(L):
    # Bounding-box sides uniform in [L/2, L]; the number of nets is chosen so the
    # sequential candidate work is roughly constant (capped for tiny nets).
    n = min(200000, max(1000, int(6.7e7 / (L * L))))
    return syn((512, 512), n, max(1, L // 2), L, 0.5, 100 + L)


def configs_threads(threads, intra_only=True):
    cfgs = [(f"-t {t}", t, "full") for t in threads]
    if intra_only:
        cfgs += [(f"-t {t} --batch 0", t, "intra") for t in threads if t > 1]
    return cfgs


def make_experiments(THREADS_ALL, THREADS, MID):
    """THREADS_ALL: fine thread sweep; THREADS: coarse sweep; MID: thread count
    used for the single-configuration studies (6 = physical cores here)."""
    T, TMAX = MID, THREADS[-1]
    return {
        # Thread scaling on the public cases (pre-routing stage).
        "threads": dict(
            cases=[(c, PUBLIC[c]) for c in ("public1", "public2", "public3", "public4")],
            configs=[("--seq", 1, "seq")] + configs_threads(THREADS_ALL), repeat=5),
        # Whole program (all stages, output written) vs. the original router.
        "fullflow": dict(
            cases=[(c, PUBLIC[c]) for c in ("public2", "public3", "public4")],
            configs=[("ORIG", 1, "orig"), ("-t 1", 1, "full"), (f"-t {T}", T, "full"), (f"-t {TMAX}", TMAX, "full")],
            repeat=3, full=True),
        # Thread scaling on the ISPD08-derived cases (pre-routing stage).
        "ispd": dict(
            cases=list(ISPD.items()),
            configs=[("--seq", 1, "seq")] + configs_threads(THREADS_ALL), repeat=5),
        # Whole program on the ISPD08-derived cases; outputs compared with the original.
        "ispdfull": dict(
            cases=list(ISPD.items()),
            configs=[("ORIG", 1, "orig"), ("-t 1", 1, "full"), (f"-t {T}", T, "full"), (f"-t {TMAX}", TMAX, "full")],
            repeat=3, full=True),
        # Where the main thread's time goes (profiled), initial vs. reroute stage.
        "breakdown": dict(
            cases=[("public4", PUBLIC["public4"]), ("newblue7", ISPD["newblue7"])],
            configs=[("-t 1 --profile", 1, "seq"), (f"-t {T} --profile", T, "full"),
                     (f"-t {T} --batch 0 --profile", T, "intra"),
                     ("-t 1", 1, "noprof"), (f"-t {T}", T, "noprof")],
            repeat=5),
        # Net size: where does intra-net parallelism pay off?
        "netlen": dict(
            cases=[(f"L{L}", netlen_case(L)) for L in (2, 4, 8, 16, 32, 64, 128, 256)],
            configs=configs_threads(THREADS), repeat=3),
        # Congestion density (capacity) with a realistic, power-law net mix.
        "density": dict(
            cases=[(f"d{d}", syn((256, 256), 60000, 1, 128, d, 200, "powerlaw", 1.5, 0.15))
                   for d in (0.25, 0.5, 0.75, 1.0, 1.5, 2.0)],
            configs=[("-t 1", 1, "full"), (f"-t {T}", T, "full"), (f"-t {T} --batch 0", T, "intra"),
                     (f"-t {TMAX}", TMAX, "full")], repeat=3),
        # Grid size with nets proportional to the area.
        "gridsize": dict(
            cases=[(f"g{g}", syn((g, g), g * g // 4, 1, g // 4, 0.6, 300 + g, "powerlaw", 1.8, 0.15))
                   for g in (128, 256, 512, 1024)],
            configs=[(f"-t {t}", t, "full") for t in THREADS], repeat=3),
        # Scheduling and synchronization of intra-net evaluation.
        "sched": dict(
            cases=[("public4", PUBLIC["public4"]), ("L64", netlen_case(64)), ("L16", netlen_case(16))],
            configs=[("-t 1 --batch 0", 1, "seq")] + [
                (f"-t {T} --batch 0 {x}", T, "intra") for x in (
                    "--sched static", "--sched cyclic", "--sched dynamic --chunk 1",
                    "--sched dynamic --chunk 4", "--sched dynamic --chunk 16", "--sched dynamic --chunk 64",
                    "--sync barrier", "--spin 0", "--pin")]
            + [(f"-t {T} --sync barrier", T, "full")], repeat=3),
        # Grain (minimum work per thread) for intra-net parallelism.
        "grain": dict(
            cases=[("public4", PUBLIC["public4"]), ("L32", netlen_case(32))],
            configs=[("-t 1", 1, "seq")] + [(f"-t {T} --grain {g}", T, "full")
                                             for g in (64, 256, 512, 1024, 2048, 4096, 16384, 1000000000)],
            repeat=3),
        # Speculative window size.
        "batch": dict(
            cases=[("public3", PUBLIC["public3"]), ("public4", PUBLIC["public4"]), ("L8", netlen_case(8))],
            configs=[("-t 1", 1, "seq")] + [(f"-t {T} --batch {b}", T, "full")
                                             for b in (0, 2, 4, 8, 16, 32, 64, 128, 256, 1024)],
            repeat=3),
        # How long idle workers spin inside the Z-shape stages before sleeping.
        "activespin": dict(
            cases=[("public3", PUBLIC["public3"]), ("public4", PUBLIC["public4"]),
                   ("L8", netlen_case(8)), ("L16", netlen_case(16)), ("L64", netlen_case(64))],
            configs=[("-t 1", 1, "seq")] + [
                (f"-t {t}{b} --active-spin {sp}", t, "intra" if b else "full")
                for t in (T, TMAX) for b in ("", " --batch 0") for sp in (-1, 2000, 20000, 200000)],
            repeat=3),
    }


def parse(text):
    row = {}
    for key, pat in PATTERNS.items():
        m = re.search(pat, text)
        row[key] = m.group(1) if m else ""
    return row


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("experiments", nargs="+",
                    choices=["threads", "fullflow", "ispd", "ispdfull", "breakdown", "netlen", "density", "gridsize", "sched",
                             "grain", "batch", "activespin", "all"])
    ap.add_argument("--repeat", type=int, help="override the repeat count")
    ap.add_argument("--outdir", default=os.path.join(ROOT, "results"))
    ap.add_argument("--threads", default="1,2,3,4,5,6,8,10,12",
                    help="thread counts of the fine sweep (the coarse sweep keeps 1, 2, 4, "
                         "MID and the largest two)")
    ap.add_argument("--mid", type=int, default=6,
                    help="thread count for single-configuration studies (physical cores)")
    ap.add_argument("--list", action="store_true", help="print the runs and exit")
    ap.add_argument("--binary", default=PAR, help="pthread router to run (default bin/hw4_pthread)")
    args = ap.parse_args()
    t_all = sorted({int(x) for x in args.threads.split(",")} | {1})
    t_coarse = sorted({t for t in t_all if t in (1, 2, 4, args.mid)} | set(t_all[-2:]))
    EXPERIMENTS = make_experiments(t_all, t_coarse, args.mid)
    names = sorted(EXPERIMENTS) if "all" in args.experiments else args.experiments
    if args.list:
        for name in names:
            exp = EXPERIMENTS[name]
            print(f"{name}: repeat {exp['repeat']}, cases {[c for c, _ in exp['cases']]}")
            for cfg in exp["configs"]:
                print("   ", cfg[0])
        return
    host = socket.gethostname().split(".")[0]
    cpu = ""
    try:
        with open("/proc/cpuinfo") as f:
            cpu = next(l.split(":", 1)[1].strip() for l in f if l.startswith("model name"))
    except (OSError, StopIteration):
        pass
    print(f"host {host} ({cpu}), {os.cpu_count()} cpus", flush=True)
    os.makedirs(args.outdir, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="zroute_exp_") as tmp:
        for name in names:
            exp = EXPERIMENTS[name]
            repeat = args.repeat or exp["repeat"]
            full = exp.get("full", False)
            path = os.path.join(args.outdir, f"exp_{name}.csv")
            t0 = time.time()
            bad = []
            with open(path, "w", newline="") as fcsv:
                w = csv.DictWriter(fcsv, fieldnames=FIELDS)
                w.writeheader()
                for case, spec in exp["cases"]:
                    if isinstance(spec, list):
                        inp = os.path.join(tmp, f"{case}.txt")
                        subprocess.run([sys.executable, GEN] + spec + ["-o", inp], check=True,
                                       stderr=subprocess.DEVNULL)
                    else:
                        inp = spec
                    out = os.path.join(tmp, "out.txt")
                    sums = set()
                    # Repeats outermost: configurations are interleaved so slow
                    # drifts of the machine affect all of them alike.
                    for r in range(repeat):
                        for cfg, threads, mode in exp["configs"]:
                            if cfg == "ORIG":
                                cmd = [ORIG, inp, out]
                            else:
                                cmd = [args.binary, inp, out] + cfg.split()
                                if not full:
                                    cmd += ["--pre-only", "--no-output"]
                            res = subprocess.run(cmd, capture_output=True, text=True)
                            if res.returncode != 0:
                                print(f"  run failed: {' '.join(cmd)}\n{res.stderr}", flush=True)
                                continue
                            if full:
                                # Whole-program runs: the output file must equal the original's.
                                ref = os.path.join(tmp, f"{case}.orig.out")
                                if cfg == "ORIG":
                                    os.replace(out, ref)
                                elif os.path.exists(ref) and not filecmp.cmp(ref, out, shallow=False):
                                    print(f"  OUTPUT DIFFERS from original: {case} {cfg}", flush=True)
                                    bad.append(f"{case} {cfg} (output)")
                            row = parse(res.stdout)
                            if row["checksum"]:
                                sums.add(row["checksum"])
                            row.update(experiment=name, case=case, config=cfg, threads=threads,
                                       mode=mode, repeat=r, host=host)
                            w.writerow(row)
                        fcsv.flush()
                    if len(sums) > 1:
                        bad.append(case)
                    print(f"  {name}/{case}: done ({len(sums)} distinct checksum)", flush=True)
            status = "OK" if not bad else f"CHECKSUM MISMATCH in {bad}"
            print(f"{name}: {time.time() - t0:.0f} s -> {path} [{status}]", flush=True)


if __name__ == "__main__":
    main()
