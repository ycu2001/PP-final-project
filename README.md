# Parallelization and Performance Analysis of the Pre-Routing Stage in Global Routing

Parallel Programming (NYCU, Fall 2026) final project, **Team 23**.

Pattern routing builds the initial solution of a global router: every two-pin net
evaluates many Z-shaped candidate paths against a congestion map that changes after
each net is routed. We parallelize this **pre-routing stage** (initial Z routing plus
four rounds of Z reroute) of an existing sequential router with **Pthreads, OpenMP, and
MPI**. All three versions follow one rule:

> **Evaluate in parallel, commit in order.** The candidates of one net are split among
> workers, each worker keeps its local best `(cost, index)`, the minimum is selected with
> the original tie-breaking, and nets are committed in the original order.

As a result, every parallel version produces output **byte-identical** to the
sequential router.

**Final report:** [`PP_Final_Report_Team23.pdf`](PP_Final_Report_Team23.pdf)

## Team

| Member | Part |
|---|---|
| Hsi-Min Hsiao | Pthreads version, profiling, cross-version benchmarking |
| Kai-Hsin Chen | OpenMP version, schedule study |
| Chin-Yu Yang | Sequential baseline router (`src_origin`), MPI version, ISPD 2008 test cases |

## Key results

Pre-routing time on an Intel i5-10500 (6 cores / 12 hardware threads), 6 threads or
ranks, mean of 5 runs.

| Case | Pthreads | OpenMP | MPI |
|---|---:|---:|---:|
| **Speedup vs. own 1 thread / rank** | | | |
| public4 | 2.15× | 2.38× | 2.27× |
| newblue5 | 2.29× | 1.93× | 1.68× |
| newblue5_z16 | 2.12× | 4.13× | 3.70× |
| newblue7 | 1.94× | 1.50× | 1.26× |
| **Speedup vs. original sequential program** | | | |
| public4 | 6.3× | 2.3× | 2.3× |
| newblue5_z16 | 9.6× | 4.1× | 3.7× |
| newblue7 | 3.4× | 1.4× | 1.3× |

- OpenMP and MPI scale best on heavy nets (`_z16`). Pthreads is the most stable on full
  designs because it also batches small nets speculatively and parallelizes the
  overflow-net scan, which accounts for 97% of reroute time on newblue7.
- Pthreads first tunes the sequential code (1 thread is 1.7–4.6× faster than the
  original), so its relative speedup is lower but its wall time is the lowest.

See the report for the full analysis.

## Repository layout

```
.
├── PP_Final_Report_Team23.pdf   final report (ACM sigconf)
├── report/                      LaTeX source of the report (main.tex, references.bib, figures/)
├── src_origin/                    sequential baseline router (the program we parallelize)
├── Pthread/                     Pthreads version, tests, experiments, and results
│   ├── src_yang_pthread/        source code and Makefile
│   ├── METHOD.md                design notes
│   ├── tests/  experiments/  tools/  results/
├── src_kai/                     another sequential router from a member's course
│                                assignment (not used in the final evaluation)
└── testcase/                    public1–4 and ispd08.zip (ISPD 2008 cases as two-pin nets)
```

<!-- TODO (Kai-Hsin, Chin-Yu): add the OpenMP and MPI folders here once uploaded. -->

## Build and run

Requirements: Linux, GCC with C++17 and pthreads (we used GCC 12.2), Python 3 for the
experiment scripts.

```bash
# Sequential baseline -> bin/hw4
make -C src_origin
mkdir -p output
./bin/hw4 testcase/public1.txt output/public1.out

# Pthreads version -> Pthread/bin/hw4_pthread (run from Pthread/)
cd Pthread
make -C src_yang_pthread
mkdir -p output
./bin/hw4_pthread ../testcase/public4.txt output/public4.out -t 6
bash tests/run_tests.sh        # correctness: output must match the baseline ("failed 0")
```

ISPD 2008 test cases: `unzip testcase/ispd08.zip -x '__MACOSX/*' -d testcase/`
(newblue5, newblue7, and their `_z16` variants, which keep only nets with at least 16
Z candidates).

More options and how to reproduce every experiment: [`Pthread/README.md`](Pthread/README.md)
and [`Pthread/experiments/README.md`](Pthread/experiments/README.md).

## Building the report

The report uses the ACM `acmart` class (`sigconf`). Either upload `report/` to Overleaf
and compile with pdfLaTeX, or run `tectonic -X compile main.tex` inside `report/`.
Copy the result to `PP_Final_Report_Team23.pdf` at the repository root.

## References

The main related work is listed in the report: FastRoute (Pan and Chu, ASP-DAC 2007),
NCTU-GR 2.0 (Liu et al., TCAD 2013), FastGR (Liu et al., TCAD 2023), and InstantGR
(Xiao et al., TCAD 2026). Test cases are derived from the ISPD 2008 Global Routing
Contest benchmarks (Nam et al., ISPD 2008).
