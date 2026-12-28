# 重現實驗（在其他機器上）

## 需要的環境

| 項目 | 本機（NYCU PP 叢集，class_nodes） | 其他機器的要求 |
|---|---|---|
| OS | Debian 12, Linux 6.1 | 任何 Linux |
| CPU | Intel i5-10500 VM：12 vCPU = 6 核 12 緒，3.1 GHz | x86-64（ARM 也可以編譯，但沒測過）；最好 ≥ 6 個實體核心 |
| 編譯器 | GCC 12.2（`g++ -std=c++17 -O2 -pthread -ffp-contract=off`） | GCC ≥ 9 或 Clang ≥ 10，需支援 C++17 和 pthreads |
| Python | 3.11，只用標準函式庫 | Python ≥ 3.8（產生測資、跑實驗用） |
| 其他工具 | bash, coreutils（`cmp`, `mktemp`） | 同左 |
| 畫圖 | matplotlib（只有 `plots.py` 需要） | 可以在任何地方畫，例如自己的筆電 |
| 排程器 | Slurm（`-c 12`，每人 1 個 job、最多 30 分鐘） | 不需要；直接執行即可 |

不要加 `-march=native` 或 `-ffast-math`：前者會讓數據和這裡的不可比，後者會讓 cost 的浮點結果和原版不一致。

## 需要複製的檔案

整個 repository（`src_origin/`、`testcase/`、`Pthread/`）。testcase 約 25 MB（不含 ISPD08）。
`bin/`、`Pthread/bin/`、`Pthread/output/` 不用複製，因為會重新產生。

## 步驟

```bash
make -C src_origin                                   # 在 repository 根目錄：產生 bin/serial（原版）
cd Pthread                                          # 以下都在 Pthread/ 底下執行
make -C src_yang_pthread                            # 產生 Pthread/bin/hw4_pthread
lscpu > results/machine.txt; g++ --version >> results/machine.txt   # 記錄硬體
bash tests/run_tests.sh                             # 正確性：必須是 "failed 0"
python3 experiments/run_experiments.py all --mid <實體核心數> --threads 1,2,4,...,<邏輯CPU數>
python3 experiments/plots.py                        # 需要 matplotlib；輸出 results/figures/*.pdf 與 results/summary.txt
```

- `--mid`：只跑單一 thread 數的實驗（排程、grain、batch、壅塞程度）要用多少 threads。建議設成實體核心數。
- `--threads`：thread 數的掃描範圍。粗掃描會自動取 1、2、4、mid 和最大的兩個值。
- `--list`：只列出要跑的設定，不執行。
- 全部實驗在這裡約 20–30 分鐘；每組實驗也可以單獨跑，例如 `run_experiments.py netlen`。
- 合成測資用固定 seed 產生在 `$TMPDIR` 裡，結束後自動刪除，不占家目錄空間。
- 在 Slurm 叢集上執行：`sbatch -c <N> --wrap "python3 experiments/run_experiments.py netlen"`。
  同一組實驗請放在同一個 job 裡，確保在同一台機器上比較。

## 讓結果可比較的注意事項

- 機器上不要有其他負載。每次執行要獨占所有核心，因為 worker 在 Z-shape 階段會 spin。
- 如果有 SMT（Hyper-Threading），超過實體核心數之後加速會停滯甚至下降。這裡就是這樣（6 核 12 緒）。
- 如果有 root 權限，可以把 CPU governor 設成 `performance`。
- `plots.py` 目前寫死畫 6 和 12 threads 的曲線；換機器後如果 `--mid` 不是 6，要改 `plots.py` 裡的對應設定。
