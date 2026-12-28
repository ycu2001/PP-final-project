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
├── MPI/                         MPI router
│   ├── main_mpi.cpp             candidate evaluation and global path selection
│   ├── Makefile                 builds bin/main_mpi
│   ├── benchmark_balance.py     rank scaling and MPI_Allreduce timings
│   └── README.md                usage notes
├── OpenMP/                      OpenMP router
│   ├── src/                     source code (`main_omp.cpp`) and Makefile
│   ├── run_all.sh               batch runs for public and ISPD cases
│   ├── results/                 schedule study data
│   └── README.md                usage notes
└── testcase/                    public1–4 and ispd08.zip (ISPD 2008 cases as two-pin nets)
```

## Build and run

Requirements: Linux, GCC with C++17, pthreads, and OpenMP (we used GCC 12.2), Python 3
for the experiment scripts.

```bash
# Sequential baseline -> bin/serial
make -C src_origin
mkdir -p output
./bin/serial testcase/public1.txt output/public1.out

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

### MPI

Each rank reads the same input and maintains its own congestion map. For each
net evaluated in parallel, ranks use `MPI_Allreduce` with `MPI_MINLOC` to select
the lowest-cost path. The lowest candidate index wins ties, so all ranks apply
the same update. Only rank 0 writes the output.

Install an MPI implementation that provides `mpicxx` and `mpirun` (e.g., Open MPI).
Run these commands from the **repository root** to compare two MPI ranks with
the sequential baseline. If the files match, `cmp` exits silently.

```bash
make -C src_origin
make -C MPI
mkdir -p output
./bin/serial testcase/public1.txt output/public1_seq.out
mpirun -np 2 ./bin/main_mpi testcase/public1.txt output/public1_mpi.out cyclic
cmp output/public1_seq.out output/public1_mpi.out
```

The optional final argument controls how ranks divide the candidates.
`cyclic` (default) assigns them round-robin. `block` assigns contiguous ranges.
`adaptive` uses cyclic scheduling when there are at least two candidates per
rank on average. Otherwise, each rank evaluates all candidates locally.

#### MPI benchmark

Use Python 3.6+ to benchmark cyclic scheduling. This example runs each
configuration five times and checks that output hashes agree across runs
and rank counts for each case.

```bash
python3 MPI/benchmark_balance.py ./bin --cases public1 public4 --ranks 1 2 4 6 --runs 5
```

The script overwrites two files in the repository root.

- `mpi_allreduce.csv` summarizes timings and speedups relative to one rank.
  The `threads` column counts MPI ranks. `total_ms` covers initial Z routing
  and Z rerouting on rank 0.
- `mpi_allreduce_raw.csv` records the call count and time spent in
  `MPI_Allreduce` for each rank in each run.

See [MPI/README.md](MPI/README.md) for additional examples in Chinese.

### OpenMP

Each net is still committed in the original order. OpenMP parallelizes only the
Z-shape candidate evaluation of that net: threads split the candidates, each thread
keeps a local best `(cost, index)`, and the original tie-breaking selects the path.

The thread count is compiled into `OpenMP/src/main_omp.cpp` (`num_threads(6)`).
Run these commands from the **repository root** to compare the OpenMP router with
the sequential baseline. If the files match, `cmp` exits silently.

```bash
make -C src_origin
make -C OpenMP/src
mkdir -p output
./bin/serial testcase/public1.txt output/public1_seq.out
./OpenMP/hw4 testcase/public1.txt output/public1_omp.out
cmp output/public1_seq.out output/public1_omp.out
```

`make -C OpenMP/src` writes the executable to `OpenMP/hw4`. To change the thread
count, edit `num_threads` in `OpenMP/src/main_omp.cpp` and rebuild. Batch runs and
log naming are described in [`OpenMP/README.md`](OpenMP/README.md).

## Building the report

The report uses the ACM `acmart` class (`sigconf`). Either upload `report/` to Overleaf
and compile with pdfLaTeX, or run `tectonic -X compile main.tex` inside `report/`.
Copy the result to `PP_Final_Report_Team23.pdf` at the repository root.

## References

The main related work is listed in the report: FastRoute (Pan and Chu, ASP-DAC 2007),
NCTU-GR 2.0 (Liu et al., TCAD 2013), FastGR (Liu et al., TCAD 2023), and InstantGR
(Xiao et al., TCAD 2026). Test cases are derived from the ISPD 2008 Global Routing
Contest benchmarks (Nam et al., ISPD 2008).
