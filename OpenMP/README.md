# OpenMP: Parallelizing Z-shape Pre-Routing with OpenMP

Based on the sequential router in `src_yang`, this version parallelizes the pre-routing stage (initial Z routing and 4 rounds of Z reroute).
Each net is still committed in the original order; parallelism is used only when selecting the Z-shape candidate path of that net.

The executable is generated at `OpenMP/hw4`.

## Build

```bash
cd src
make
```

On success, this produces `OpenMP/hw4`. To remove the executable:

```bash
cd src
make clean
```

## Run


```bash
./hw4 <input file> <output file>
```

Example:
```bash
./hw4 ../testcase/public1.txt ./public1.out
```

ISPD08 test cases must first be unzipped from the repository root:

```bash
unzip testcase/ispd08.zip -x '__MACOSX/*' -d testcase/
```

## Changing the thread count

The thread count is written on line 327 of `src/main_omp.cpp`, and is currently 6:

```cpp
#pragma omp parallel num_threads(6)
```

To change it to another value, for example 12:

1. Change `num_threads(6)` on line 327 of `src/main_omp.cpp` to `num_threads(12)`.
2. Rebuild:

```bash
cd src
make
```

3. If you will run `run_all.sh`, also update `a` in the script so that it matches the thread count just written into the program:

```bash
a=12
```

`a` is used only to name log files (for example `log/case1_12core_1.log`) and does not change the thread count actually used by the program. The real thread count is determined by line 327 of `main_omp.cpp`. After editing the source, you must `make` again; otherwise you will still run the old `./hw4`.

## Batch run

After confirming that `./hw4` has been built and that `a` matches the thread count on line 327:

```bash
bash run_all.sh
```

The script runs public1–4 and the ISPD08 test cases 5 times each, and writes logs to `log/`.
