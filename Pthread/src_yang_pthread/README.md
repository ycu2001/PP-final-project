# src_yang_pthread：用 Pthreads 平行化 Z-shape pre-routing

以 `src_yang/main.cpp` 為基礎。nets 仍依原本順序逐條 commit，平行化只用在「挑選 Z-shape 路徑」上。
**輸出與原版 `src_yang` 逐位元組相同**（public1–4、所有設定都已用 `cmp` 驗證）。

## 編譯與執行

```bash
module load pp
cd Pthread                             # 以下指令都在 Pthread/ 底下執行
make -C src_yang_pthread               # 產生 bin/hw4_pthread（Pthread/bin/）
mkdir -p output
run -c 6 -- ./bin/hw4_pthread ../testcase/public4.txt output/public4.out
run -c 12 -- ./bin/hw4_pthread ../testcase/public4.txt output/public4.out -t 6 --check
```

| 參數 | 說明 |
|---|---|
| `-t N` | thread 數（含 main thread），預設為 affinity mask 裡的 CPU 數（也就是 `run -c`） |
| `--grain N` | 每個 thread 至少分到 N 次邊評估才多開一個 thread；`work = 候選數 × 路徑長` < 2N 的 net 直接序列評估（預設 1024） |
| `--batch N` | speculative inter-net window 大小；0 表示只做 intra-net 平行（預設 32） |
| `--sched static\|cyclic\|dynamic`, `--chunk N` | intra-net 候選的分配方式 |
| `--sync spin\|barrier` | worker 同步方式：spin（閒置 worker 先 spin，再睡 condvar）或 `pthread_barrier` |
| `--active-spin N` | Z-shape 階段內閒置 worker spin 多少次 PAUSE 後睡眠（預設 20000，約 1 ms；-1 表示一直 spin） |
| `--seq` | 不建 pool，純序列（與 `-t 1` 相同的 evaluator） |
| `--profile` | 印出主執行緒在 initial／reroute 兩階段的時間拆解（`[Profile]` 行：eval、sync、verify、recompute、commit、scan_nets、scan_edges、other），以及 overflow 掃描的負載不平衡；只多 1–4% 時間 |
| `--check` | 每條 net 都再用**原版演算法**（建出每條候選路徑再算 `pathCost`）重算一次，比對選出的路徑，回報 mismatch 數 |

## 做法

1. **不配置記憶體的 evaluator**：原版每個候選都會建一個 `std::vector<Point>` 再算 cost。新版沿路徑順序直接走邊累加 cost，
   浮點加總順序與原版相同，所以 cost 逐位元相同；只有勝出的候選才建路徑。編譯時加 `-ffp-contract=off` 禁止 FMA。
   這一步本身是序列優化，`-t 1` 已經包含。
2. **Intra-net 平行（提案的核心）**：固定的 pthread pool（main thread 是 tid 0）。一條 net 的候選依 index 分給 k 個 thread，
   k = min(threads, work/grain)。各 thread 保留 local best (cost, idx)，最後用字典序 reduce，
   等同序列版 `cost < bestCost` 的 tie-breaking（取最小 index）。
   - 閒置的 worker 先 spin 約 1 ms 再睡：futex 喚醒（約數十 µs）比一條 net 的評估還貴，所以要先 spin；
     但一直 spin 又會和 main thread 搶實體核心，所以要設上限。
     其他 stage（maze／length-opt 裡偶爾呼叫的 Z）一律序列評估。
3. **Speculative inter-net batching（提案 §3.3 的 optional extension，結果仍完全相同）**：
   連續 B 條小 net 為一個 window。phase 1 平行地以 window 開始時的 usage 快照挑選並建好路徑；
   phase 2 由 main thread 依序 commit。Z/L 候選只會用到 net bbox 內的邊，所以只要 window 內較早 commit 的 net
   沒有改動這個 bbox 內的任何邊（用 edge stamp 檢查），speculative 結果就等於序列結果；否則以當下狀態重算。
   reroute 時，在快照上扣掉該 net 自己的舊路徑（對應序列版先 rip-up 再評估）。
4. **平行掃描 overflow nets**：reroute／maze 每輪的 `usesOverflow` 掃描改成依 net index 分塊平行掃，再依 thread 順序串接，
   順序與序列版相同。

## 結果

完整結果、圖表與分析見 `../results/RESULTS.md`，方法說明見 `../METHOD.md`。重點如下（cmpt047，6 threads，pre-routing 階段）：

- public4：1 thread 673 ms → 6 threads 313 ms（**2.15×**），和原版 src_yang（1967 ms）相比 6.3×；public3 是 2.06×。
- 長 net（bbox 邊長 128）在 6 threads 達到 4.15×；中等大小的 net 最難平行。
- 每條 net 都用 `pthread_barrier` 同步時，比序列還慢；spin 等待加上上限是必要的。
- 正確性：126 項測試全部通過，輸出和原版逐位元組相同。
