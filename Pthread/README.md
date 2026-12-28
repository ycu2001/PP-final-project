# Pthread: Pthreads Parallelization of Pre-Routing (Hsi-Min Hsiao)

This version parallelizes the pre-routing stage of `src_origin` (initial Z routing plus
four rounds of Z reroute) with Pthreads. Nets are still committed in the original
order, so the **output is byte-identical to the original `src_origin`**.

## Approach

1. **Sequential tuning.** Each Z candidate's cost is summed along its three segments
   instead of building a full path per candidate. The per-edge formula and summation
   order are unchanged (compiled with `-ffp-contract=off`), so costs stay bit-identical.
   One thread is 1.7–4.6× faster than the original; all speedups use this tuned
   1-thread run as the baseline.
2. **Persistent spin thread pool (big nets).** Threads are created once. For each big
   net, the main thread publishes a job through an atomic control word; workers
   evaluate a static block of candidates, store their local best `(cost, index)` in a
   cache-line-aligned slot, and signal an atomic counter. The main thread reduces and
   commits. Idle workers spin for about 1 ms, then sleep on a condition variable.
3. **Exact speculative batching (small nets).** Up to 32 consecutive small nets are
   routed in parallel against a snapshot of the usage map, then committed in order by
   the main thread. A net is recomputed only if an earlier net in the window changed an
   edge inside its bounding box, which keeps the result exact.
4. **Parallel overflow-net scan.** Before each reroute round, threads scan contiguous
   blocks of nets for paths that use overflowed edges; the per-thread lists are
   concatenated in thread order, giving the same list as the sequential scan.

## Contents

| Path | Description |
|---|---|
| `src_yang_pthread/` | Source code (`main.cpp`, `Makefile`), option reference, `bench.sh` |
| `METHOD.md` | Design notes: sequential tuning, thread pool, speculative batching, overflow scan |
| `tests/run_tests.sh` | Correctness suite: byte-for-byte `cmp` against the original, plus per-net `--check` |
| `experiments/` | Experiment runner (`run_experiments.py`), plotting (`plots.py`, `plot_compare.py`), reproduction guide |
| `tools/gen_synth.py` | Synthetic test-case generator (fixed seeds) |
| `results/` | Raw data (`exp_*.csv`), three-version comparison (`compare_all.csv`), figures (`figures/`), `RESULTS.md` |

`METHOD.md`, `results/RESULTS.md`, `src_yang_pthread/README.md`, and
`experiments/README.md` are written in Chinese.

## Quick start

Run the commands below from `Pthread/`. Test cases are read from the repository's
`../testcase/`.

```bash
make -C ../src_origin            # original program -> ../bin/serial (reference for correctness)
make -C src_yang_pthread       # Pthreads version -> bin/hw4_pthread
mkdir -p output
./bin/hw4_pthread ../testcase/public4.txt output/public4.out -t 6
bash tests/run_tests.sh        # must report "failed 0"
```

## Main options

| Option | Default | Meaning |
|---|---|---|
| `-t N` | CPUs in the affinity mask | Number of threads, including the main thread |
| `--batch N` | 32 | Speculative window size; `0` = intra-net parallelism only |
| `--grain N` | 1024 | Edge evaluations per extra thread; nets with less than `2N` work run serially |
| `--sched S` | `static` | Candidate split: `static`, `cyclic`, or `dynamic` |
| `--sync M` | `spin` | `spin` (thread pool) or `barrier` (`pthread_barrier`, for comparison) |
| `--check` | off | Re-evaluate every net with the original algorithm and count mismatches |
| `--pre-only` / `--no-output` | off | Stop after pre-routing / skip writing the output (for timing) |
| `--profile` | off | Time breakdown of the main thread |

## Results at a glance

6 threads, pre-routing stage, Intel i5-10500 (6 cores / 12 hardware threads):

| Case | Speedup vs. tuned 1 thread | Speedup vs. original |
|---|---:|---:|
| public4 | 2.15× | 6.3× |
| newblue5 | 2.29× | 5.1× |
| newblue7 | 1.94× | 3.4× |
| newblue5_z16 | 2.12× | 9.6× |

On newblue7, the parallel overflow scan raises reroute speedup to 3.16× (OpenMP 1.05×,
MPI 0.96×). See `results/RESULTS.md` and the final report for details.
