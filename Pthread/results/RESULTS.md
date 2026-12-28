# 實驗結果

方法說明在 `../METHOD.md`，重現方式在 `../experiments/README.md`。

- **機器**：class_nodes 的 cmpt047，Intel i5-10500 VM，12 vCPU（6 核 12 緒）。所有實驗都在同一個 Slurm job（`-c 12`）裡跑完。
- **編譯**：GCC 12.2，`-O2 -pthread -ffp-contract=off`。
- **量測方式**：每個設定重複 3 次（threads 實驗 5 次），各設定交錯執行，取中位數。
- **指標**：除了「整支程式」那一節，時間都是 **pre-routing 階段**（initial Z routing + 4 輪 Z reroute）的 wall time，單位 ms。
  speedup 都以**同一支程式的 1 thread** 為基準。
- **預設參數**：grain 1024、window 32、static 分配、spin 上限 20000。

原始資料是 `exp_*.csv`，中位數表格是 `summary.txt`，圖在 `figures/`（PDF 給報告用、PNG 方便預覽）。
舊版（worker 一直 spin、不設上限）的數據保留在 `spin_unbounded/`，可以拿來對照。

## 0. 正確性

- `tests.txt`：public1–4 加 5 種合成測資，每種跑 12 種設定加 2 種 `--check`，**126 項通過、0 失敗**。
  所有輸出都和原版 `src_yang` 逐位元組相同，逐條 net 的 mismatch 都是 0。
- 所有實驗、所有設定中，同一測資的路徑加 usage checksum 都相同。
- ISPD08 測資的驗證見第 8 節：checksum 一致，`--check` mismatch 為 0，整支程式輸出和原版逐位元組相同。

## 1. Thread 擴展性（public 測資）—— `figures/threads.pdf`

| 測資 | 原版 src_yang | 1 thread | 2 | 4 | **6** | 8 | 12 | 6 threads，無 speculation |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| public2 | 135 | 72 | 1.24× | 1.38× | 1.35× | 1.38× | 1.40× | 1.51× |
| public3 | 511 | 243 | 1.42× | 1.88× | **2.06×** | 1.84× | 1.88× | 1.81× |
| public4 | 1967 | 673 | 1.42× | 1.97× | **2.15×** | 2.07× | 1.88× | 1.95× |

- 6 threads（等於實體核心數）時最好。public4：673 ms → 313 ms，和原版相比 **6.3×**。
- speculative batching 在 public3／4 上再多 6–10%。public2 太小（72 ms），反而是不開比較好；它在 6 threads 的 5 次量測分成兩群（53／44 ms），變異很大。
- 超過 6 threads 時，額外的 thread 只能共用實體核心，所以不再變快。

## 2. 整支程式（含 maze、length-opt、寫檔）—— `summary.txt` 中的 fullflow

| 測資 | 原版 | 1 thread | 6 threads | 12 threads |
|---|---:|---:|---:|---:|
| public2 | 217 | 162 | 135 | 138 |
| public3 | 767 | 531 | 381 | 384 |
| public4 | 4547 | 3182 | **2783** | 2819 |

public4 整支程式剩下約 2.5 s 的序列時間，大部分是 length-opt，不在這次平行化的範圍內。

## 3. Net 大小（合成，512×512，總工作量大致固定）—— `figures/netlen.pdf`

| bbox 邊長 L | 2 | 4 | 8 | 16 | 32 | 64 | 128 | 256 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 thread（ms） | 221 | 268 | 158 | 353 | 323 | 263 | 250 | 383 |
| 6 threads | 1.78× | 2.17× | 1.38× | 1.77× | 1.47× | 2.61× | **4.15×** | 3.54× |
| 12 threads | 1.63× | 1.99× | 0.97× | 1.34× | 1.08× | 2.37× | 3.85× | **4.75×** |
| 6 threads，無 speculation | 1.55× | 1.93× | 0.97× | 0.99× | 1.20× | 2.55× | 2.95× | 3.53× |

- **長 net（L ≥ 64）**：intra-net 平行有效，L128 在 6 threads 達到 4.15×。L256 的 12 threads 達到 4.75×，這是唯一 SMT 有幫助的情況（運算密集）。
- **中等 net（L = 8–32）**：最難平行。單條 net 的工作量太小，不足以觸發 intra-net 平行；只能靠 speculative batching，加速 1.4–1.8×。
- **極小 net（L ≤ 4）**：主要靠 speculative batching 和 overflow 掃描的平行。

## 4. 壅塞程度與問題規模 —— `figures/density_grid.pdf`

壅塞程度（256×256、6 萬條 power-law nets；以 6 threads 對 1 thread）：

| 平均需求 ÷ capacity | 0.25 | 0.5 | 0.75 | 1.0 | 1.5 | 2.0 |
|---|---:|---:|---:|---:|---:|---:|
| 1 thread（ms） | 130 | 132 | 434 | 717 | 774 | 783 |
| 6 threads | 1.61× | 1.69× | **2.33×** | 1.90× | 1.66× | 1.70× |
| 6 threads，無 speculation | 1.44× | 1.48× | 2.10× | 1.46× | 1.47× | 1.45× |
| speculative 衝突率 | 3.2% | 3.2% | 3.3% | 1.4% | 1.1% | 1.1% |

- d ≤ 0.5 時沒有 overflow，幾乎不需要 reroute。
- d = 0.75 時 reroute 占大部分時間，而 reroute 的 overflow 掃描平行得很好，所以加速最高。
- 嚴重壅塞時，大量 nets 每輪都要重繞，序列的 commit 比例升高，加速下降。
- 衝突率一直很低，speculation 幾乎不會白做。

問題規模（grid g×g，nets = g²/4）：128² 是 1.38×，256² 是 1.56×，512² 是 2.25×，1024² 是 **2.93×**（以 6 threads 計）。問題越大，同步成本的比例越低。

## 5. 排程與同步方式（6 threads，無 speculation）—— `figures/sched.pdf`

| 設定 | public4 | L64 | L16 |
|---|---:|---:|---:|
| 1 thread | 677 | 267 | 354 |
| static / cyclic | 345 / 349 | 102 / 100 | 359 / 360 |
| dynamic，chunk 1 / 4 / 16 | 339 / 341 / 346 | 110 / 100 / 105 | 360 / 360 / 357 |
| dynamic，chunk 64 | 417 | **201** | 359 |
| static，pin 在固定 CPU | 343 | 104 | 362 |
| static，`pthread_barrier` | **752** | **548** | 357 |

- 同一條 net 的每個候選長度都一樣（W+H），所以 static、cyclic、dynamic 的差異都在雜訊範圍內。
- chunk 64 太大：一條 net 的候選切不出 6 塊，負載不平均。
- `pthread_barrier`（每條 net 兩次 futex 同步）比序列還慢，這證明同步成本主導了效能。
- L16 沒有任何 net 達到平行門檻，所以每種設定都約等於 1 thread。

## 6. Grain 與 window 大小（6 threads）—— `figures/grain_batch.pdf`

- **Grain**：public4 在 256–1024 之間最好（2.2×）；到 16384 時大多數 net 都不平行，掉到 1.4×。
  L32 的曲線不規則：L32 的 net 剛好卡在門檻附近，grain 決定了 team 大小是 1 還是 2，team 為 2 時同步成本划不來。
- **Window 大小**：2–4 太小，每個 window 都要同步一次，比不開 speculation 還差；16–128 最好；1024 時衝突率升到約 20%，開始變差。
  window 32 時衝突率：public3 4.1%、public4 5.0%、L8 0.7%；其中真的需要改選路徑的只有 0.1–0.9%。

## 7. 閒置 worker 的 spin 上限 —— `figures/spin.pdf`

| 設定 | public4 | L16 |
|---|---:|---:|
| 1 thread | 675 | 355 |
| 6 threads：一直 spin ／上限 20000（預設） | 312 / 318 | 200 / 194 |
| 6 threads 無 speculation：一直 spin ／上限 20000 | 337 / 364 | **393** / 359 |
| 12 threads：一直 spin ／上限 20000 | 369 / 358 | 275 / 271 |
| 12 threads 無 speculation：一直 spin ／上限 20000 | **463** / 345 | **604** / 358 |
| 上限 2000（6 / 12 threads） | 362 / 651 | 270 / 449 |

- 一直 spin 的 worker 會和 main thread 搶實體核心。沒有平行工作時（例如 L16 無 speculation），反而比 1 thread 還慢，12 threads 時慢更多。
- 上限設 20000 次 PAUSE（約 1 ms）就能消除這個問題，6 threads 的預設情況也沒有變慢。
- 上限太短（2000）時，worker 頻繁睡眠再被喚醒，很差。

## 8. ISPD08 測資（隊友新增，`testcase/ispd08_*.txt`）—— `exp_ispd.csv`、`exp_ispdfull.csv`

這兩組在 **cmpt050** 跑（同型號的 VM，另一個 job），所以不要和前面 cmpt047 的數字畫在同一張圖。
pre-routing 每個設定 5 次、整支程式 3 次，取中位數。

| 測資 | 格點 | 容量 | nets | pre-routing 後 overflow 邊（總量） |
|---|---|---:|---:|---|
| newblue5_z16 | 637×640 | 44 | 37,258 | 0 |
| newblue7_z16 | 488×490 | 106 | 95,258 | 0 |
| newblue5 | 637×640 | 44 | 595,440 | 17（42） |
| newblue7 | 488×490 | 106 | 1,096,588 | 197（4051） |

**正確性**：
- 每個測資的 18 種 pre-routing 設定，checksum 都只有一種。
- `--check`（6 threads）逐條 net 和原演算法比對：4 個測資的 mismatch 都是 0。
- 整支程式的輸出檔：1、6、12 threads 都和原版 `bin/serial` 逐位元組相同。

**Pre-routing（ms）**

| 測資 | 原版 | 1 thread | 2 | 4 | **6** | 12 | 6 threads，無 speculation | 6 threads 比原版 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| newblue5_z16 | 1287 | 283 | 1.60× | 2.07× | **2.14×** | 2.08× | 1.89× | 9.7× |
| newblue7_z16 | 1224 | 293 | 1.23× | 1.54× | **1.46×** | 1.04× | 1.11× | 6.1× |
| newblue5 | 1999 | 900 | 1.51× | 2.17× | **2.28×** | 2.15× | 2.02× | 5.1× |
| newblue7 | 2534 | 1458 | 1.37× | 1.72× | **1.95×** | 1.75× | 1.74× | 3.4× |

（原版的數字取自整支程式執行時印出的 initial + reroute 時間。）

**整支程式（ms）**

| 測資 | 原版 | 1 thread | 6 threads | 12 threads |
|---|---:|---:|---:|---:|
| newblue5_z16 | 1339 | 369 | **213** | 226 |
| newblue7_z16 | 1345 | 468 | **380** | 461 |
| newblue5 | 2873 | 1856 | **1273** | 1296 |
| newblue7 | 6381 | 5438 | **4592** | 4646 |

觀察：
- newblue5 系列的加速和 public3／4 差不多（約 2.1–2.3×）。
- **newblue7_z16 最差（1.46×）**。它的 speculation 衝突率高：81,805 條 net 裡 24,419 條要重算（約 30%，public4 約 5%）。
  無 speculation 時也只有 1.11×，因為多數 net 太小，不值得 intra-net 平行。
- newblue7 的 reroute 階段加速很好（861 → 277 ms，3.1×），但 initial routing 只有 1.28×（593 → 465 ms）。
  原因的實測拆解見第 9 節。
- 整支程式中，newblue7 6 threads 時 pre-routing 只占 0.74 s，剩下約 3.8 s 是沒有平行化的 maze 和 length-opt。

## 9. 主執行緒時間拆解（`--profile`）—— `figures/breakdown.pdf`、`exp_breakdown.csv`

cmpt047，每個設定 5 次取中位數。

**量法**：`--profile` 把主執行緒在 initial 和 reroute 兩個階段的時間，**互斥地**分到下面幾類。
- 同一時間只屬於一類，所以各類加起來就等於該階段的 wall time。實測和 stage timer 差不到 0.1 ms。
- 計時用 TSC，每次切換只要幾 ns。開了 `--profile` 的 pre-routing 時間只多 1–4%（例如 public4 6 threads：305 → 325 ms）。
- 開不開都產生相同 checksum。

| 類別 | 內容 | 平行？ |
|---|---|---|
| eval | 候選評估。6 threads 時是主執行緒自己那一份（含 speculation 中建路徑），以及沒進 window 的 net | 是 |
| sync | 發布工作、等其他 thread 做完（包含 overflow 掃描的等待） | 平行的代價 |
| verify | speculation 的 bbox stamp 檢查 | 序列 |
| recompute | 衝突 net 的重算 | 序列 |
| commit | 拆舊路徑、寫回 usage、標記 stamp | 序列 |
| scan_nets | 找經過 overflow 邊的 net（主執行緒那一份） | 是 |
| scan_edges | 找 overflow 邊（全格點掃描） | 序列 |
| other | 排序、切 window | 序列 |

**結果（ms）**

| 測資・階段 | 設定 | 總計 | eval | sync | verify | recompute | commit | scan_nets | other |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| public4 initial | 1 thread | 251 | 223 | 0 | 0 | 0 | 11 | 0 | 17 |
| | 6 threads | 161 | 62 | 23 | 6 | 8 | 21 | 0 | 26 |
| public4 reroute | 1 thread | 430 | 150 | 0 | 0 | 0 | 16 | 259 | 3 |
| | 6 threads | 162 | 43 | 9 | 2 | 4 | 16 | 80 | 5 |
| newblue7 initial | 1 thread | 612 | 492 | 0 | 0 | 0 | 37 | 0 | 83 |
| | 6 threads | 502 | 169 | 77 | 22 | 46 | 78 | 0 | 111 |
| newblue7 reroute | 1 thread | 866 | 17 | 0 | 0 | 0 | 5 | 840 | 1 |
| | 6 threads | 285 | 7 | 119 | 1 | 4 | 5 | 144 | 1 |

（scan_edges 都只有 2–3 ms，表中省略。「6 threads，無 speculation」的數字在 CSV 和圖裡。）

**newblue7 的 initial routing 為什麼只快 1.22×**
1. 候選評估本身有平行化：492 → 169 ms（2.9×）。
2. 剩下的時間大多是序列部分，6 threads 時合計 257 ms，占 51%：
   - other 111 ms，其中 83 ms 是 110 萬條 net 的排序；
   - commit 78 ms；
   - recompute 46 ms；
   - verify 22 ms。
3. speculation 讓序列部分**變多**：
   - commit 從 37 ms 增加到 78 ms。路徑是別的核心建的，要從別的 cache 搬過來，另外還要標記 stamp。
   - 衝突率 6.3%（68,088／1,082,259），重算花 46 ms。
   - verify 和切 window 再多約 50 ms。
4. 不用 speculation 更差（590 ms）。110 萬條 net 裡只有 13,453 條大到值得 intra-net 平行，所以 eval 幾乎沒變（492 → 451 ms）。

結論：原本「小 net 多、commit 是序列」的推測是對的。實測再補充兩點：
- 排序也是不能忽略的序列成本。
- speculation 本身會讓序列的 commit 變成約兩倍。

**newblue7 的 reroute 為什麼快 3.0×**
1. reroute 的時間 **97% 花在找 overflow net**（840／866 ms），Z-shape 重算只有 17 ms。這個測資每輪只有約 6,000 條 net 要重繞，但每輪都要把 110 萬條 net 的路徑全部檢查一遍。
   所以 reroute 的加速其實是 overflow 掃描的平行加速，不是 Z-shape 評估的。
2. 掃描平行後，主執行緒自己那份是 144 ms，但還要再等 119 ms（sync）。原因是**負載不平衡**：
   - net 依編號切成 6 段；
   - 最慢那段的工作量（路徑邊數）是平均的 1.59 倍，時間是平均的 1.60 倍。
   - 時間的不平衡和工作量的不平衡幾乎一樣，所以問題在**分配不均**，不是某些核心比較慢。
3. public4 也一樣：reroute 單執行緒時 60% 是掃描（259／430 ms），工作量不平衡 1.82 倍。

**可改進之處**（還沒做）：
- 掃描改成依路徑長度切塊，或動態分配，可以消掉大部分的 119 ms 等待。
- 更根本的做法是用 bitmap 標記 overflow 邊，取代 `unordered_set` 查詢。但這屬於序列最佳化，要和平行化分開報告。

## 結論

1. 照提案的 intra-net 平行（加上 thread pool 和 spin 同步）：public4 1.95×，長 net 最高 4.15×（6 核）。
2. 加上 speculative inter-net batching 之後，小 net 也能平行：public4 **2.15×**，而且結果仍和序列版逐位元相同。
3. 同步方式是最關鍵的設計。每條 net 用 barrier 同步時，比序列還慢；改成 spin 等待並設定上限後才有加速。
4. 加速的上限受三件事限制：
   - net 的大小分佈：public 測資多為小 net；
   - 序列的部分：commit、衝突重算、排序；
   - 實體核心數：6 核。
