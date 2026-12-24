# 方法說明：用 Pthreads 平行化 Global Routing 的 Pre-routing 階段

實作在 `src_yang_pthread/main.cpp`，以 `src_yang` 為基礎；編譯、參數與結果見 `src_yang_pthread/README.md`，實驗重現見 `experiments/README.md`。

## 1. 要平行化什麼

`src_yang` 的流程如下，本專案的範圍是前兩步，也就是 **pre-routing**：

1. **Initial routing**：nets 依 Manhattan 長度由長到短逐條處理。每條 net 列舉所有 Z-shape 候選，選 cost 最小的，然後 commit（更新 edge usage）。
2. **Z-shape reroute**（4 輪）：找出經過 overflow 邊的 nets，依序 rip-up 舊路徑、重新挑 Z-shape、再 commit。
3. Maze routing（A*）與 wirelength optimization：不在範圍內，維持序列。

候選與 cost（對應提案的式 (1)，μ = 3、λ = 15）：
- W×H 的 bbox 有 (W−1) 個 HVH 和 (H−1) 個 VHV 候選；沒有 Z 時（1×1）改比兩條 L。直線 net 只有一條路徑。
- 每條邊的 cost = 1 + 3·(u+1)/c + 15·max(0, u+1−c)，沿路徑累加。
- 每條 net 的工作量是 O((W+H)²)，因為有 O(W+H) 個候選、每個長 W+H。
- 以 **cost 嚴格較小才更新**的方式選擇，相同 cost 時取列舉順序最前面的（index 最小）。

**正確性目標**：平行版選出的每一條路徑都要和序列版**逐位元相同**，所以最終輸出檔也要逐位元組相同。這比「overflow 一樣好」嚴格。

## 2. 方法

### 2.0 序列優化：不配置記憶體的 evaluator（`addEdgeCost`、`hvhCost`／`vhvCost`）

原版對每個候選都 `push_back` 出一條完整路徑，再跑 `pathCost`。新版直接沿 HVH／VHV 的三段 run 逐邊累加，只有勝出的候選才建路徑。

為了逐位元相同：
- 逐邊的算式和累加順序都和原版 `pathCost` 完全一樣。浮點加法不滿足結合律，所以不用 prefix sum。
- 編譯時加 `-ffp-contract=off`，禁止編譯器把乘加合併成 FMA。

這一步本身就讓 pre-routing 快約 2～3 倍（public2 1.9 倍、public4 2.9 倍），`-t 1` 已包含。之後所有 speedup 都以 `-t 1` 為基準，避免把序列優化算成平行的功勞。

### 2.1 Intra-net 平行：同一條 net 的候選分給多個 thread（提案的核心）

```
            main thread (tid 0)                  workers (tid 1..k-1)
 net i:  publish job ──(epoch++)──────────────▶ 看到新 epoch
         評估自己那份候選                          評估自己那份候選
         等 done == k-1   ◀──────(done++)──────  寫 local best
         reduce (cost, idx) → commit 路徑
```

- **固定的 thread pool**（`ZThreadPool`）：thread 只建立一次，每條 net 只做「發布、等待」，不會重新 `pthread_create`。
- **Team 大小**（`teamFor`）：k = min(T, 候選數 × 路徑長 / grain)，grain 預設 1024。
  工作量不夠的小 net 就在 main thread 上直接序列評估，因為同步成本比評估本身還高。
- **分配方式**（`runShare`）：
  - `static`：連續區塊，預設
  - `cyclic`：交錯分配
  - `dynamic`：用 atomic counter，每次取一個 chunk
- **Reduction**：每個 thread 只寫自己的 slot（對齊 64 bytes，避免 false sharing），內容是 local best (cost, idx)。
  main 以字典序 (cost, idx) 取最小，等同序列版「取最小 index」的 tie-breaking。評估期間 usage 是唯讀的，所以不需要 lock 或 atomic。
- **同步**（`dispatch`、`waitForCtrl`）：
  - `spin`（預設）：main 寫入 `ctrl = (epoch << 16) | k`；worker 用 PAUSE 指令 spin 等待 epoch 改變，做完後把 `done` 加一，main spin 等 `done == k−1`。
    把 k 和 epoch 放在同一個 atomic 裡，不參與的 worker 就不會讀到正在被改寫的 job。
  - **先 spin，再睡眠**（`waitForCtrl`）：閒置的 worker 先 spin 20000 次 PAUSE（約 1 ms），之後才睡在 condvar 上；main 發布工作時，如果有 worker 在睡，就 broadcast 叫醒它們。
    - 不能一開始就睡：futex 喚醒要數十 µs，比一條 net 的評估還貴（實驗：每條 net 都用 `pthread_barrier` 的版本比序列還慢）。
    - 也不能一直 spin：在這台 6 核 12 緒的機器上，spin 中的 worker 會和 main thread 搶同一個實體核心，拖慢 main 上的序列工作。
      沒有平行工作的情況（例如小 net 且關掉 speculative batching）甚至比 1 thread 還慢；thread 數超過實體核心時更嚴重。
      設定 spin 上限後，用不到的 worker 會去睡，這個干擾就消失了（`activespin` 實驗）。
  - **只在 Z-shape 階段使用 pool**（`ZPoolActive`、`setActive`）。maze 和 length-opt 階段偶爾也會呼叫 Z-shape，
    但前後隔著很長的序列工作，worker 早就睡了，所以這些呼叫一律在 main thread 上序列評估。
  - `barrier`（對照組）：每條 net 呼叫兩次 `pthread_barrier_wait`。

### 2.2 Speculative inter-net batching：讓小 net 也能平行（提案 §3.3 的延伸）

public 測資的 net 平均長度只有 3～8，單靠 intra-net 平行，加速上限很低（Amdahl）。所以把**連續的小 net** 組成一個 window（預設 32 條），分兩個 phase（`routeSequence`、`speculate`、`bboxDirty`）：

1. **Phase 1（平行）**：window 內每條 net 由一個 thread 負責，用「window 開始時的 usage 快照」選出路徑並建好。
2. **Phase 2（main thread，依原順序）**：逐條驗證並 commit。如果 window 內較早 commit 的 net 改動過這條 net **bbox 內的任何一條邊**，就用當下的 usage 重算這條 net；否則直接採用 speculative 的結果。

**為什麼結果和序列版完全相同**：Z／L 候選只會用到 bbox 內的邊。如果 bbox 內沒有任何邊被改過，這條 net 看到的 usage 就和序列版看到的完全一樣，選出的路徑自然相同。

實作細節：
- **衝突偵測**：每條被改動的邊記下 window 編號（edge stamp），每個 row 和 column 也各有一個 stamp，可以快速略過整排沒被改過的邊。
- **Reroute 的特殊處理**：序列版會先把 net 自己的舊路徑 rip-up 再評估。speculative 評估時（`SegAdj`），在快照上扣掉它自己舊路徑的 usage，等同先做了 rip-up。
- 如果新路徑和舊路徑相同，usage 沒有變化，就不需要標記。
- 大 net（k > 1）不進 window，自己單獨用 2.1 的 intra-net 平行處理。因為 net 依長度排序，大 net 會集中在前面。

### 2.3 平行掃描 overflow nets（`overflowNets`）

每輪 reroute 前，要找出「路徑經過 overflow 邊」的 nets，這在序列版裡是 reroute 最耗時的部分。做法是依 net index 切成連續區塊平行掃描，再依 thread 順序串接，產生的候選清單和序列版完全相同。

## 3. 正確性驗證

| 方法 | 內容 |
|---|---|
| 輸出比對 | `tests/run_tests.sh`：public1–4 加 5 種合成測資（壅塞、極小、長 net、非正方形、嚴重 overflow），各跑 12 種設定（threads、排程、barrier、window、pin），輸出都要和 `src_yang` 用 `cmp` 比對完全相同 |
| 逐條 net 檢查 | `--check`：每條 net 再用**原版演算法**（建出每條候選路徑再算 `pathCost`）重算一次，比對選出的路徑；用很小的 grain 和 window，強制讓平行路徑被大量使用 |
| Checksum | 每次執行都印出所有路徑加 usage map 的 FNV hash；實驗中同一測資在所有設定下必須相同 |

## 4. 實驗設計（`experiments/run_experiments.py`）

- 量測 pre-routing 階段的 wall time（`--pre-only --no-output`）；speedup 以 `-t 1` 為基準，原版 `src_yang` 另外列出。
- 每個設定重複 3～5 次，各設定交錯執行，取中位數；同一組實驗在同一台節點上跑。
- 合成測資（`tools/gen_synth.py`，固定 seed）用來控制提案列的變數：
  - net 大小：bbox 邊長 L = 2…256，總工作量固定
  - 壅塞程度：平均需求 ÷ capacity = 0.25…2.0
  - grid 大小：128²…1024²
- 參數掃描：thread 數 1–12、排程方式、同步方式、grain、window 大小。

## 5. 參數

| 參數 | 預設 | 作用 |
|---|---|---|
| `-t N` | affinity 的 CPU 數 | thread 數（含 main） |
| `--grain N` | 1024 | 每個 thread 至少分到 N 次邊評估才多開一個 thread |
| `--batch N` | 32 | speculative window 大小；0 表示只做 intra-net |
| `--sched` / `--chunk` | static / 8 | 候選的分配方式 |
| `--sync` | spin | `spin` 或 `barrier` |
| `--active-spin N` | 20000 | Z-shape 階段內，閒置 worker spin 多少次 PAUSE 後睡眠；-1 表示一直 spin 到階段結束 |
| `--spin N` | 20000 | 同上，用於 Z-shape 階段以外 |
| `--pin` | 關 | 把 thread 綁在固定 CPU 上 |
| `--pre-only` / `--no-output` | 關 | 只跑 pre-routing／不寫輸出（實驗用） |
| `--check` | 關 | 逐條 net 和原版演算法比對 |
| `--profile` | 關 | 主執行緒時間拆解（用 TSC 計時，類別互斥，加總等於階段時間） |

## 6. 限制與可延伸的方向

- 序列的部分仍限制了加速：phase 2 commit、衝突重算、nets 排序、`collectOverflowEdges`。
  排序如果平行化，相同長度的 nets 順序會變，結果就不再逐位元相同，所以沒有做。
- 測試機器只有 6 個實體核心，超過 6 threads 之後沒有幫助。
- 把 cost 乘上 capacity 變成整數，就能用 prefix sum，每條 net 從 O((W+H)²) 降到 O(W+H)，而且 tie 的判定是精確的。
  代價是會改變原版的浮點 tie-breaking，結果不再和 `src_yang` 逐位元相同，所以沒有實作。
- Maze routing 和 wirelength optimization（public4 約占 2 秒）不在範圍內。
