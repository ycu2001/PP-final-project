#!/usr/bin/env python3
"""From MPI, run python3 benchmark_balance.py ../bin."""
import argparse
import csv
import hashlib
import random
import re
import subprocess
import tempfile
from decimal import Decimal
from pathlib import Path

CASES = (
    "public1", "public2", "public3", "public4",
    "ispd08_newblue5", "ispd08_newblue5_z16",
    "ispd08_newblue7", "ispd08_newblue7_z16",
)
RANKS = (1, 2, 3, 4, 5, 6, 8, 10, 12)
RUNS = 5
HEADER = (
    "case", "config", "threads", "runs", "host", "initial_ms", "reroute_ms",
    "total_ms", "initial_speedup", "reroute_speedup", "total_speedup",
    "allreduce_calls", "rank0_ms", "rank_mean_ms", "rank_max_ms",
    "rank0_overhead_pct", "mean_us_per_call",
)
TIMING = re.compile(r"\[Time analys\] (Initial Z-shape routing|Z-shape routing total): ([\d.]+) ms")


COLLECTIVE = re.compile(r"\[Z Allreduce\] rank=(\d+) calls=(\d+) ms=([\d.]+)")


def measure(binary, case, ranks, route, local=False):
    if route.exists():
        route.unlink()
    command = ["mpirun"]
    if local:
        command.append("--oversubscribe")
    command.extend(["-np", str(ranks), str(binary), str(case), str(route), "cyclic"])
    log = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         universal_newlines=True)
    matches = TIMING.findall(log.stdout)
    times = {name: Decimal(value) for name, value in matches}
    if log.returncode or len(matches) != 2 or len(times) != 2 or not route.is_file():
        raise RuntimeError(f"Failed on {case.stem}, {ranks} ranks:\n{log.stdout}")
    digest = hashlib.sha256(route.read_bytes()).digest()
    rows = sorted((int(rank), int(calls), Decimal(ms))
                  for rank, calls, ms in COLLECTIVE.findall(log.stdout))
    if ([rank for rank, _, _ in rows] != list(range(ranks))
            or len({calls for _, calls, _ in rows}) != 1):
        raise RuntimeError(f"Invalid MPI timing data. Rebuild with make mpi.\n{log.stdout}")
    initial = times["Initial Z-shape routing"]
    reroute = times["Z-shape routing total"]
    return initial, reroute, rows[0][1], [ms for _, _, ms in rows], digest


def summarize(samples, host, cases, workers, repeats):
    # total_ms is initial + reroute on rank 0, not whole-program time.
    for case in cases:
        for ranks in workers:
            runs = samples[case, ranks]
            if len(runs) != repeats:
                raise ValueError(f"Incomplete measurements for {case}, {ranks} ranks")
            initial = sum(i for i, _, _, _ in runs) / repeats
            reroute = sum(r for _, r, _, _ in runs) / repeats
            total = initial + reroute
            if ranks == 1:
                base_initial, base_reroute, base_total = initial, reroute, total

            counts = {n for _, _, n, _ in runs}
            if len(counts) != 1:
                raise ValueError(f"Inconsistent call counts for {case}, {ranks} ranks")
            calls = counts.pop()
            rank0 = sum(ms[0] for _, _, _, ms in runs) / repeats
            mean = sum(sum(ms) for _, _, _, ms in runs) / (ranks * repeats)
            peak = sum(max(ms) for _, _, _, ms in runs) / repeats
            yield (
                case, "mpi", ranks, repeats, host,
                f"{initial:.3f}", f"{reroute:.3f}", f"{total:.3f}",
                f"{base_initial / initial:.3f}",
                "" if base_reroute < 1 or not reroute else f"{base_reroute / reroute:.3f}",
                f"{base_total / total:.3f}",
                calls, f"{rank0:.6f}", f"{mean:.6f}", f"{peak:.6f}",
                f"{100 * rank0 / total:.3f}", f"{1000 * mean / calls:.6f}" if calls else "",
            )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bins", type=Path)
    parser.add_argument("--local", action="store_true",
                        help="Allow Open MPI oversubscription and use a separate local output")
    parser.add_argument("--cases", nargs="+", choices=CASES, default=CASES)
    parser.add_argument("--ranks", nargs="+", type=int, default=RANKS,
                        help="MPI ranks to test (1 is always included for speedup)")
    parser.add_argument("--runs", type=int, default=RUNS)
    args = parser.parse_args()
    if args.runs < 1 or min(args.ranks) < 1:
        parser.error("Ranks and runs must be positive")
    workers = sorted(set(args.ranks) | {1})
    cases = list(dict.fromkeys(args.cases))
    binary = args.bins.resolve() / "main_mpi"
    root = args.bins.resolve().parent
    if not (root / "testcase").is_dir():
        root = Path(__file__).resolve().parents[1]
    inputs = {case: root / "testcase" / f"{case}.txt" for case in cases}
    for path in [binary, *inputs.values()]:
        if not path.is_file():
            parser.error(f"Missing file: {path}")
    host = subprocess.check_output(["hostname"], universal_newlines=True).strip()
    samples = {(case, ranks): [] for case in cases for ranks in workers}
    jobs = list(samples)
    rng = random.Random(42)
    hashes = {}
    name = "mpi_allreduce_local" if args.local else "mpi_allreduce"
    output = root / (name + ".csv")
    raw = root / (name + "_raw.csv")
    with tempfile.TemporaryDirectory() as tmp, raw.open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(("case", "ranks", "run", "host", "initial_ms", "reroute_ms",
                         "rank", "allreduce_calls", "allreduce_ms"))
        route = Path(tmp) / "route"
        for repeat in range(1, args.runs + 1):
            rng.shuffle(jobs)
            for case, ranks in jobs:
                print(f"{host} run {repeat}/{args.runs}: {case} {ranks} ranks", flush=True)
                initial, reroute, calls, timings, digest = measure(
                    binary, inputs[case], ranks, route, args.local)
                if hashes.setdefault(case, digest) != digest:
                    raise ValueError(f"Route mismatch: {case}, {ranks} ranks")
                samples[case, ranks].append((initial, reroute, calls, timings))
                for rank, ms in enumerate(timings):
                    writer.writerow((case, ranks, repeat, host, initial, reroute, rank, calls, ms))
                stream.flush()


    with tempfile.TemporaryDirectory(dir=str(root)) as tmp:
        pending = Path(tmp) / output.name
        with pending.open("w", newline="") as stream:
            writer = csv.writer(stream)
            writer.writerow(HEADER)
            writer.writerows(summarize(samples, host, cases, workers, args.runs))
        pending.replace(output)
    print(f"Wrote {len(samples)} rows to {output} and rank samples to {raw}")


if __name__ == "__main__":
    main()
