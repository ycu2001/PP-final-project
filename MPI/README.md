# MPI 全域繞線器

程式將 Z 形候選路徑分配給多個 MPI rank 評估。平行評估時，各 rank 透過 `MPI_Allreduce` 和 `MPI_MINLOC` 選出成本最低的候選路徑，最後由 rank 0 寫出繞線結果。

## 編譯與執行

需要 GNU Make、支援 C++17 的編譯器，以及提供 `mpicxx` 和 `mpirun` 的 MPI 環境（例如 Open MPI）。以下指令均從專案根目錄執行。

```sh
make -C MPI
mkdir -p output
mpirun -np 2 ./bin/main_mpi testcase/public1.txt output/public1.out cyclic
```

`-np 2` 啟動兩個 MPI 行程。程式依序接受輸入檔、輸出檔及選填的排程模式。所有 rank 都需要能讀取輸入檔。

| 模式 | 候選路徑分配方式 |
| --- | --- |
| `cyclic`（預設） | 各 rank 輪流取得候選路徑 |
| `block` | 每個 rank 負責一段連續的候選路徑 |
| `adaptive` | 平均每個 rank 至少有兩條候選路徑時才平行分配 |

## 檢查結果

執行上述範例後，再用單一 rank 執行同一份測資。

```sh
mpirun -np 1 ./bin/main_mpi testcase/public1.txt output/public1_single.out
cmp output/public1_single.out output/public1.out
```

若兩個檔案完全相同，`cmp` 會回傳 0 且沒有輸出。可替換成 `testcase/` 下的 public2 至 public4 測試。執行 `make -C MPI clean` 可移除編譯出的執行檔。

## 效能測試

編譯後，從專案根目錄使用 Python 3.6 以上版本執行以下指令。

```sh
python3 MPI/benchmark_balance.py ./bin --cases public1 public2 public3 public4 --ranks 1 2 4 --runs 3
```

腳本使用 cyclic 排程，每組測試執行三次，以 1 rank 為加速比基準，並用 SHA-256 比對同一測資的輸出。省略 `--cases` 時還需要在 `testcase/` 提供 ispd08_newblue5、ispd08_newblue7 及兩者的 _z16 版本（副檔名均為 .txt）。

結果會覆寫根目錄的 `mpi_allreduce.csv`（平均值與加速比）及 `mpi_allreduce_raw.csv`（每輪各 rank 的計時）。彙整表的 `threads` 表示 MPI rank 數，`total_ms` 是 rank 0 的初始繞線與重新繞線耗時總和。若本機 Open MPI 的可用 slots 不足，可加上 `--local` 做功能測試，結果另存為 `mpi_allreduce_local.csv` 和 `mpi_allreduce_local_raw.csv`。
