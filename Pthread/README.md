# Pthread：用 Pthreads 平行化 pre-routing（Hsi-Min Hsiao）

以 `src_yang` 為基礎，用 Pthreads 平行化 initial Z routing 和 4 輪 Z reroute。
nets 仍依原本順序 commit，**輸出和原版 `src_yang` 逐位元組相同**。

## 資料夾

| 路徑 | 內容 |
|---|---|
| `src_yang_pthread/` | 程式碼（`main.cpp`、`Makefile`）、參數說明、`bench.sh` |
| `METHOD.md` | 方法說明：sequential tuning、thread pool、speculative batching、parallel overflow scan |
| `tests/run_tests.sh` | 正確性測試：和原版輸出用 `cmp` 比對，加上 `--check` 逐條 net 檢查 |
| `experiments/` | 跑實驗（`run_experiments.py`）、畫圖（`plots.py`、`plot_compare.py`）、重現說明 |
| `tools/gen_synth.py` | 產生合成測資（固定 seed） |
| `results/` | 實驗原始數據（`exp_*.csv`）、三個版本的比較（`compare_all.csv`）、圖（`figures/`）、`RESULTS.md` |

## 快速開始

以下指令在 `Pthread/` 底下執行；測資用 repository 根目錄的 `../testcase/`。

```bash
make -C ../src_yang            # 原版 → ../bin/hw4（正確性比對用）
make -C src_yang_pthread       # Pthreads 版 → bin/hw4_pthread
mkdir -p output
./bin/hw4_pthread ../testcase/public4.txt output/public4.out -t 6
bash tests/run_tests.sh        # 必須是 "failed 0"
```

常用參數：`-t N`（thread 數）、`--batch N`（speculative window，預設 32）、
`--grain N`（預設 1024）、`--check`（逐條 net 和原版演算法比對）。完整列表見 `src_yang_pthread/README.md`。
