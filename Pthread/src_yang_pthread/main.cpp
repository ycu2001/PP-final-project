// Pthreads version of src_yang: intra-net parallel Z-shape candidate evaluation.
//
// Nets are still routed and committed one by one in the same order as the
// sequential router.  For one net, the Z-shape candidates are split among a
// persistent pool of pthreads; each thread reads the shared (read-only during
// evaluation) usage map, keeps a thread-local best (cost, candidate id), and
// the main thread reduces them with the same tie-breaking as the sequential
// loop (lowest candidate id among equal costs).  Small nets are evaluated
// serially because synchronization would cost more than the work itself.
#include <pthread.h>
#include <sched.h>
#if defined(__x86_64__) || defined(__i386__)
#include <immintrin.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <chrono>
#include <queue>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <sys/types.h>

// Wall-clock timings include work, checks, and logging within each scope.
// Stage totals include their per-round timings; do not add both together.
class StageTimer {
  public:
    explicit StageTimer(std::string label)
        : label(std::move(label)), start(std::chrono::steady_clock::now()) {}
    ~StageTimer() {
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - start).count();
        std::ostringstream line;
        line.setf(std::ios::fixed);
        line.precision(3);
        line << "[Time analys] " << label << ": " << ms << " ms\n";
        std::cout << line.str();
    }

  private:
    std::string label;
    std::chrono::steady_clock::time_point start;
};

static bool ensureDir(const std::string &dir) {
    if (dir.empty()) {
        return true;
    }
    std::size_t start = 0;
    while (start < dir.size()) {
        std::size_t pos = dir.find('/', start);
        std::string part = dir.substr(0, pos == std::string::npos ? dir.size() : pos);
        if (!part.empty()) {
            struct stat st {};
            if (stat(part.c_str(), &st) != 0) {
                if (mkdir(part.c_str(), 0755) != 0) {
                    return false;
                }
            } else if (!S_ISDIR(st.st_mode)) {
                return false;
            }
        }
        if (pos == std::string::npos) {
            break;
        }
        start = pos + 1;
    }
    return true;
}

static bool ensureParentDirectory(const std::string &file) {
    std::size_t pos = file.find_last_of("/\\");
    if (pos == std::string::npos) {
        return true;
    }
    return ensureDir(file.substr(0, pos));
}

struct Point {
    int x = 0;
    int y = 0;
};

struct Segment {
    Point a;
    Point b;
};

struct Net {
    std::string name;
    Point src;
    Point dst;
    int manhattan = 0;
    int wirelength = 0;
    std::vector<Point> path;
    std::vector<Segment> segments;
};

struct EdgeKey {
    int x = 0;
    int y = 0;
    bool horizontal = true;

    bool operator==(const EdgeKey &other) const {
        return x == other.x && y == other.y && horizontal == other.horizontal;
    }
};

struct EdgeHash {
    std::size_t operator()(const EdgeKey &e) const noexcept {
        std::size_t h = static_cast<std::size_t>(e.x) * 73856093u;
        h ^= static_cast<std::size_t>(e.y) * 19349663u;
        h ^= e.horizontal ? 0x9e3779b9u : 0u;
        return h;
    }
};

// ---------------------------------------------------------------------------
// Parallel arg-min over Z-shape candidates with a persistent pthread pool.
// ---------------------------------------------------------------------------

struct ZBest {
    double cost = std::numeric_limits<double>::infinity();
    int idx = -1;
};

// Lexicographic (cost, idx) order: reproduces the sequential loop, which keeps
// the first candidate that reaches the minimum (strict '<' update).
static inline bool zBetter(double cost, int idx, const ZBest &b) {
    return cost < b.cost || (cost == b.cost && idx < b.idx);
}

class Router;

// One net's candidate set: indices [0, nH) are HVH paths with split offset
// i+1, indices [nH, nH+nV) are VHV paths with split offset i-nH+1.  This is
// exactly the order in which the sequential baseline enumerates them.
struct ZJob {
    const Router *router = nullptr;
    Point src;
    Point dst;
    int nH = 0;
    int n = 0;
};

enum class Sched { Static, Cyclic, Dynamic };
enum class SyncMode { Spin, Barrier };

struct PoolConfig {
    int threads = 1;
    Sched sched = Sched::Static;
    SyncMode sync = SyncMode::Spin;
    int chunk = 8;               // dynamic scheduling chunk (candidates)
    long long grain = 1024;      // edge evaluations per thread before using one more thread
    long long spinLimit = 20000; // pause iterations before an idle worker sleeps
                                 // (outside the Z-shape stages, see ZPoolActive)
    long long activeSpin = 20000; // same inside the Z-shape stages (-1 = never sleep);
                                  // bounded so workers a stage does not need stop
                                  // competing with the main thread for the cores
    bool pin = false;
};

static const char *schedName(Sched s) {
    switch (s) {
    case Sched::Static: return "static";
    case Sched::Cyclic: return "cyclic";
    case Sched::Dynamic: return "dynamic";
    }
    return "?";
}

// Spin-wait hint: PAUSE on x86, YIELD on ARM, nothing elsewhere.
static inline void cpuRelax() {
#if defined(__x86_64__) || defined(__i386__)
    _mm_pause();
#elif defined(__aarch64__) || defined(__arm__)
    __asm__ __volatile__("yield");
#endif
}

// --profile: exclusive breakdown of the main thread's time in the Z-shape
// stages.  The main thread is always in exactly one category; prof::sw()
// charges the time since the last switch to the current category and moves to
// a new one, so the categories of a stage add up to its wall time.  Uses the
// TSC on x86 (a few ns per switch), calibrated against steady_clock.
namespace prof {
enum Cat { Other, Eval, Sync, Verify, Recompute, Commit, ScanEdges, ScanNets, NCat };
static const char *const kNames[NCat] = {"other",  "eval",   "sync",       "verify",
                                         "recompute", "commit", "scan_edges", "scan_nets"};
enum Cnt { Nets, SpecNets, Conflicts, BigNets, NCnt };
static const char *const kCntNames[NCnt] = {"nets", "spec_nets", "conflicts", "big_nets"};
inline bool on = false;
inline int stage = 2; // 0 initial routing, 1 Z-shape reroute, 2 not reported
inline int cur = Other;
inline std::uint64_t last = 0;
inline std::uint64_t ticks[3][NCat] = {};
inline long long counts[3][NCnt] = {};
// Overflow-net scan balance: per call, the slowest thread's time and largest
// work (path edges) against the mean over threads, summed over calls.
inline double scanMaxT[3] = {}, scanMeanT[3] = {}, scanMaxW[3] = {}, scanMeanW[3] = {};
inline std::uint64_t tsc0 = 0;
inline std::chrono::steady_clock::time_point wall0;
inline std::uint64_t now() {
#if defined(__x86_64__) || defined(__i386__)
    return __rdtsc();
#else
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
inline void enable() {
    on = true;
    tsc0 = last = now();
    wall0 = std::chrono::steady_clock::now();
}
// Switch to category c; returns the previous one (to switch back to).
inline int sw(int c) {
    if (!on) return c;
    const std::uint64_t t = now();
    ticks[stage][cur] += t - last;
    last = t;
    const int prev = cur;
    cur = c;
    return prev;
}
inline void setStage(int s) {
    if (!on) return;
    sw(Other);
    stage = s;
}
inline void count(int c, long long n = 1) { counts[stage][c] += n; }
struct StageScope {
    explicit StageScope(int s) { setStage(s); }
    ~StageScope() { setStage(2); }
    StageScope(const StageScope &) = delete;
    StageScope &operator=(const StageScope &) = delete;
};
} // namespace prof

class ZThreadPool {
  public:
    explicit ZThreadPool(const PoolConfig &cfg);
    ~ZThreadPool();
    ZThreadPool(const ZThreadPool &) = delete;
    ZThreadPool &operator=(const ZThreadPool &) = delete;

    // Returns the best candidate.  pathLen = edges per candidate (all Z paths
    // of a net have the same Manhattan length), used to size the team.
    ZBest argmin(const ZJob &job, int pathLen);

    // Generic parallel region: fn(ctx, tid, k) runs on all k pool threads
    // (the caller is tid 0) and returns when every thread is done.
    using TaskFn = void (*)(void *ctx, int tid, int k);
    void run(TaskFn fn, void *ctx);

    // Team size argmin() would use for a net with this much work.
    int teamFor(long long work, int n) const;

    int threads() const { return cfg.threads; }

    // While active, idle workers spin without limit so that consecutive large
    // nets do not pay a futex wake-up each (that costs more than a typical
    // net's evaluation).  Inactive: workers sleep after spinLimit pauses.
    void setActive(bool on);
    const PoolConfig &config() const { return cfg; }

    long long parallelCalls = 0;
    long long serialCalls = 0;
    long long threadsUsedSum = 0;
    double parallelMs = 0.0;      // wall time of the parallel calls
    long long parallelWork = 0;   // edge evaluations done in parallel calls
    long long serialWork = 0;

  private:
    struct alignas(64) Slot {
        ZBest best;
    };
    struct WorkerArg {
        ZThreadPool *pool;
        int tid;
    };

    static constexpr std::uint64_t kExit = 0xFFFF;
    static void *workerMain(void *arg);
    void workerLoop(int tid);
    void runShare(int tid, int k);
    void dispatch(int k); // publish job/task to threads [1,k), run tid 0, wait
    std::uint64_t waitForCtrl(std::uint64_t seen);
    void pinSelf(int tid);

    PoolConfig cfg;
    std::vector<pthread_t> workers;
    std::vector<WorkerArg> args;
    std::vector<Slot> slots;
    std::vector<int> cpus;

    const ZJob *job = nullptr; // valid while a parallel call is in flight
    TaskFn task = nullptr;     // generic task instead of a ZJob
    void *taskCtx = nullptr;

    // Spin mode: ctrl = (epoch << 16) | participating thread count.
    alignas(64) std::atomic<std::uint64_t> ctrl{0};
    alignas(64) std::atomic<int> done{0};
    alignas(64) std::atomic<int> nextIdx{0};
    alignas(64) std::atomic<int> sleepers{0};
    alignas(64) std::atomic<bool> active{false};
    std::uint64_t epoch = 0;
    pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

    // Barrier mode: every worker meets the main thread twice per call.
    pthread_barrier_t startBarrier{};
    pthread_barrier_t endBarrier{};
    int barrierK = 0;
    bool barrierExit = false;
};

class Router {
  public:
    bool readInput(const std::string &path);
    void setPool(ZThreadPool *p, bool check) {
        pool = p;
        checkMode = check;
    }
    // Congestion-aware cost of candidate i of a net, accumulated edge by edge
    // in path order so it is bit-identical to pathCost(buildZShape(...)).
    double zCandidateCost(const Point &s, const Point &t, int nH, int i) const;
    // Statistics, updated from const routing helpers.
    mutable double zEvalMs = 0.0;      // time spent choosing Z-shape candidates
    mutable long long zEvalCalls = 0;  // nets whose Z candidates were evaluated
    mutable long long zCandidates = 0; // candidates evaluated
    mutable long long checkMismatches = 0;
    // Speculative inter-net batching statistics.
    long long specWindows = 0, specNets = 0, specConflicts = 0, specChanged = 0;
    double specPhase1Ms = 0, specPhase2Ms = 0, bigNetMs = 0;
    void setBatch(int b) { batch = b; }
    void setPreOnly(bool p) { preOnly = p; }
    void route();
    long long overflowSum() const; // sum over edges of max(0, usage - capacity)
    std::uint64_t checksum() const; // FNV-1a over all routes and the usage map
    bool writeOutput(const std::string &path);
    std::unordered_set<EdgeKey, EdgeHash> getOverflowEdges() const { return collectOverflowEdges(); }
    long long totalWirelength() const {
        long long total = 0;
        for (const auto &net : nets) {
            total += net.wirelength;
        }
        return total;
    }

  private:
    int width = 0;
    int height = 0;
    int hCapacity = 0;
    int vCapacity = 0;
    std::vector<Net> nets;

    // Usage counters for edges
    std::vector<std::vector<int>> hUsage; // [y][x] for edge (x,y)-(x+1,y)
    std::vector<std::vector<int>> vUsage; // [y][x] for edge (x,y)-(x,y+1)
    std::vector<std::vector<int>> hHistory; // accumulated overflow history
    std::vector<std::vector<int>> vHistory;

    ZThreadPool *pool = nullptr; // nullptr -> pure sequential evaluation
    bool checkMode = false;      // re-evaluate serially and compare winners
    int batch = 0;               // speculative window size (0/1: off)
    bool preOnly = false;        // stop after the pre-routing (Z-shape) stages

    // Edge change stamps for conflict detection inside a speculative window.
    std::vector<std::uint32_t> hStamp, vStamp; // per edge
    std::vector<std::uint32_t> hRowStamp;      // row y has a stamped h-edge
    std::vector<std::uint32_t> vColStamp;      // column x has a stamped v-edge
    std::uint32_t stamp = 0;
    void newStampWindow();
    void markPath(const std::vector<Point> &path);
    bool bboxDirty(const Net &net) const;

    // Route choice: -1 straight, -2/-3 L (vertical/horizontal first) when no
    // Z exists, otherwise the Z candidate index.  Adj subtracts usage (the
    // net's own old path during speculative rerouting).
    template <class Adj>
    double hvhCost(const Point &s, const Point &t, int split, const Adj &adj) const;
    template <class Adj>
    double vhvCost(const Point &s, const Point &t, int split, const Adj &adj) const;
    template <class Adj> int chooseRoute(const Net &net, const Adj &adj) const;
    std::vector<Point> buildChoice(const Net &net, int code) const;
    void buildChoiceInto(const Net &net, int code, std::vector<Point> &out) const;
    static void buildZShapeInto(const Point &a, const Point &b, bool horizOuter, int split,
                                std::vector<Point> &out);
    static void compressPathInto(const std::vector<Point> &pts, std::vector<Segment> &out);

    struct alignas(64) SpecSlot { // one cache line per slot header: no false sharing
        int code = 0;
        int wirelength = 0;
        std::vector<Point> path;
        std::vector<Segment> segments;
    };
    std::vector<SpecSlot> spec;
    struct SpecCtx {
        Router *router;
        const int *order;
        int count;
        bool reroute;
        alignas(64) std::atomic<int> next{0};
    };
    static void specTask(void *ctx, int tid, int k);
    void speculate(int slot, int idx, bool reroute);
    bool isBig(const Net &net) const;
    std::vector<Point> referencePath(const Net &net) const;
    void routeOneSerial(int idx, bool reroute);
    void routeSequence(const std::vector<int> &order, bool reroute);
    std::vector<int> overflowNets(const std::unordered_set<EdgeKey, EdgeHash> &over) const;

    // Routing helpers
    void initUsage();
    static int manhattan(const Point &a, const Point &b);
    std::vector<Point> buildZShape(const Point &a, const Point &b, bool horizOuter,
                                   int split) const;
    double pathCost(const std::vector<Point> &path) const;
    std::vector<Point> bestZShapePath(const Net &net) const;
    std::vector<Point> routeAStar(const Point &start, const Point &goal, double overflowWeight,
                                  double congestionWeight) const;
    std::vector<Point> shortestPathNoOverflow(const Point &start, const Point &goal) const;
    static std::vector<Segment> compressPath(const std::vector<Point> &pts);
    static int pathLength(const std::vector<Point> &pts);
    long long manhattanTotal() const {
        long long total = 0;
        for (const auto &n : nets) {
            total += n.manhattan;
        }
        return total;
    }
    void updateHistory();

    void addUsage(const std::vector<Point> &path, int delta);
    std::unordered_set<EdgeKey, EdgeHash> collectOverflowEdges() const;
    bool usesOverflow(const Net &net, const std::unordered_set<EdgeKey, EdgeHash> &over) const;

    void initialRoute();
    void rerouteZShape(int rounds);
    void mazeImprove(int rounds);
    void optimizeWirelength(int rounds);

    int mazeRoundsDone = 0;
};

int Router::manhattan(const Point &a, const Point &b) {
    return std::abs(a.x - b.x) + std::abs(a.y - b.y);
}

bool Router::readInput(const std::string &path) {
    std::ifstream in(path);
    if (!in) {
        std::cerr << "Failed to open input file: " << path << '\n';
        return false;
    }

    std::string token;
    while (in >> token) {
        if (token == "Grid") {
            in >> width >> height;
        } else if (token == "Capacity") {
            in >> hCapacity >> vCapacity;
        } else if (token == "NumNets") {
            int n = 0;
            in >> n;
            nets.reserve(n);
            for (int i = 0; i < n; ++i) {
                std::string netToken;
                Net net;
                int degree = 0;
                in >> netToken >> net.name >> degree;
                if (netToken != "Net") {
                    std::cerr << "Unexpected token while reading net: " << netToken << '\n';
                    return false;
                }
                std::vector<Point> pins;
                pins.reserve(degree);
                for (int j = 0; j < degree; ++j) {
                    std::string pinToken, pinName;
                    Point p;
                    in >> pinToken >> pinName >> p.x >> p.y;
                    if (pinToken != "Pin") {
                        std::cerr << "Unexpected token while reading pin: " << pinToken << '\n';
                        return false;
                    }
                    pins.push_back(p);
                }
                if (pins.size() != 2) {
                    std::cerr << "Only 2-pin nets are supported.\n";
                    return false;
                }
                net.src = pins[0];
                net.dst = pins[1];
                net.manhattan = manhattan(net.src, net.dst);
                nets.push_back(net);
            }
            break;
        }
    }

    if (width <= 0 || height <= 0 || hCapacity <= 0 || vCapacity <= 0) {
        std::cerr << "Invalid grid or capacity values in input.\n";
        return false;
    }

    initUsage();
    return true;
}

void Router::initUsage() {
    hUsage.assign(height, std::vector<int>(std::max(0, width - 1), 0));
    vUsage.assign(std::max(0, height - 1), std::vector<int>(width, 0));
    hHistory.assign(height, std::vector<int>(std::max(0, width - 1), 0));
    vHistory.assign(std::max(0, height - 1), std::vector<int>(width, 0));
}

std::vector<Point> Router::buildZShape(const Point &a, const Point &b, bool horizOuter,
                                       int split) const {
    std::vector<Point> path;
    buildZShapeInto(a, b, horizOuter, split, path);
    return path;
}

// Same points as the original buildZShape, written into a reusable vector.
void Router::buildZShapeInto(const Point &a, const Point &b, bool horizOuter, int split,
                             std::vector<Point> &path) {
    path.clear();
    path.push_back(a);
    Point cur = a;

    auto stepX = [&](int targetX) {
        while (cur.x != targetX) {
            cur.x += (targetX > cur.x) ? 1 : -1;
            path.push_back(cur);
        }
    };
    auto stepY = [&](int targetY) {
        while (cur.y != targetY) {
            cur.y += (targetY > cur.y) ? 1 : -1;
            path.push_back(cur);
        }
    };

    if (horizOuter) {
        stepX(split);
        stepY(b.y);
        stepX(b.x);
    } else {
        stepY(split);
        stepX(b.x);
        stepY(b.y);
    }
}

double Router::pathCost(const std::vector<Point> &path) const {
    const double congestionWeight = 3.0;
    const double overflowWeight = 15.0;
    double cost = 0.0;
    for (std::size_t i = 1; i < path.size(); ++i) {
        const Point &a = path[i - 1];
        const Point &b = path[i];
        bool horizontal = (a.y == b.y);
        int usage = 0;
        int cap = 1;
        if (horizontal) {
            int x = std::min(a.x, b.x);
            usage = (a.y >= 0 && a.y < static_cast<int>(hUsage.size()) && x >= 0 &&
                     x < static_cast<int>(hUsage[a.y].size()))
                        ? hUsage[a.y][x]
                        : 0;
            cap = hCapacity;
        } else {
            int y = std::min(a.y, b.y);
            usage = (y >= 0 && y < static_cast<int>(vUsage.size()) && a.x >= 0 &&
                     a.x < static_cast<int>(vUsage[y].size()))
                        ? vUsage[y][a.x]
                        : 0;
            cap = vCapacity;
        }
        int futureUsage = usage + 1;
        double congestion = static_cast<double>(futureUsage) / static_cast<double>(cap);
        double overflow = std::max(0, futureUsage - cap);
        cost += 1.0 + congestionWeight * congestion + overflowWeight * overflow;
    }
    return cost;
}

// Same arithmetic, in the same order, as one iteration of pathCost().
static inline void addEdgeCost(double &cost, int usage, int cap) {
    const double congestionWeight = 3.0;
    const double overflowWeight = 15.0;
    int futureUsage = usage + 1;
    double congestion = static_cast<double>(futureUsage) / static_cast<double>(cap);
    double overflow = std::max(0, futureUsage - cap);
    cost += 1.0 + congestionWeight * congestion + overflowWeight * overflow;
}

struct NoAdj {
    int h(int, int) const { return 0; }
    int v(int, int) const { return 0; }
};

// Number of times an edge lies on the given path segments (the net's own old
// route, which the sequential router rips up before re-evaluating the net).
struct SegAdj {
    const std::vector<Segment> *segs;
    int h(int y, int x) const { // edge (x,y)-(x+1,y)
        int c = 0;
        for (const Segment &g : *segs) {
            if (g.a.y == y && g.b.y == y && g.a.x != g.b.x &&
                x >= std::min(g.a.x, g.b.x) && x < std::max(g.a.x, g.b.x)) {
                ++c;
            }
        }
        return c;
    }
    int v(int x, int y) const { // edge (x,y)-(x,y+1)
        int c = 0;
        for (const Segment &g : *segs) {
            if (g.a.x == x && g.b.x == x && g.a.y != g.b.y &&
                y >= std::min(g.a.y, g.b.y) && y < std::max(g.a.y, g.b.y)) {
                ++c;
            }
        }
        return c;
    }
};

// Edge runs are walked in path order so the double sum is bit-identical to
// pathCost(buildZShape(...)).
#define Z_HRUN(Y, X0, X1)                                                                   \
    do {                                                                                    \
        const int y_ = (Y), x0_ = (X0), x1_ = (X1);                                         \
        const int *row_ = hUsage[y_].data();                                                \
        if (x1_ >= x0_) {                                                                   \
            for (int x = x0_; x < x1_; ++x) addEdgeCost(cost, row_[x] - adj.h(y_, x), hCapacity); \
        } else {                                                                            \
            for (int x = x0_; x > x1_; --x)                                                 \
                addEdgeCost(cost, row_[x - 1] - adj.h(y_, x - 1), hCapacity);               \
        }                                                                                   \
    } while (0)
#define Z_VRUN(X, Y0, Y1)                                                                   \
    do {                                                                                    \
        const int x_ = (X), y0_ = (Y0), y1_ = (Y1);                                         \
        if (y1_ >= y0_) {                                                                   \
            for (int y = y0_; y < y1_; ++y) addEdgeCost(cost, vUsage[y][x_] - adj.v(x_, y), vCapacity); \
        } else {                                                                            \
            for (int y = y0_; y > y1_; --y)                                                 \
                addEdgeCost(cost, vUsage[y - 1][x_] - adj.v(x_, y - 1), vCapacity);         \
        }                                                                                   \
    } while (0)

template <class Adj>
double Router::hvhCost(const Point &s, const Point &t, int split, const Adj &adj) const {
    double cost = 0.0;
    Z_HRUN(s.y, s.x, split);
    Z_VRUN(split, s.y, t.y);
    Z_HRUN(t.y, split, t.x);
    return cost;
}

template <class Adj>
double Router::vhvCost(const Point &s, const Point &t, int split, const Adj &adj) const {
    double cost = 0.0;
    Z_VRUN(s.x, s.y, split);
    Z_HRUN(split, s.x, t.x);
    Z_VRUN(t.x, split, t.y);
    return cost;
}
#undef Z_HRUN
#undef Z_VRUN

double Router::zCandidateCost(const Point &s, const Point &t, int nH, int i) const {
    if (i < nH) {
        return hvhCost(s, t, s.x + (t.x >= s.x ? (i + 1) : -(i + 1)), NoAdj{});
    }
    const int off = i - nH + 1;
    return vhvCost(s, t, s.y + (t.y >= s.y ? off : -off), NoAdj{});
}

// Serial version of bestZShapePath's decision (same order, same tie-breaks).
template <class Adj> int Router::chooseRoute(const Net &net, const Adj &adj) const {
    const Point &s = net.src;
    const Point &t = net.dst;
    if (s.x == t.x || s.y == t.y) {
        return -1;
    }
    const int nH = std::abs(t.x - s.x) - 1;
    const int nV = std::abs(t.y - s.y) - 1;
    double bestCost = std::numeric_limits<double>::infinity();
    int best = -1;
    for (int i = 0; i < nH; ++i) {
        const double c = hvhCost(s, t, s.x + (t.x >= s.x ? (i + 1) : -(i + 1)), adj);
        if (c < bestCost) {
            bestCost = c;
            best = i;
        }
    }
    for (int j = 0; j < nV; ++j) {
        const double c = vhvCost(s, t, s.y + (t.y >= s.y ? (j + 1) : -(j + 1)), adj);
        if (c < bestCost) {
            bestCost = c;
            best = nH + j;
        }
    }
    if (best >= 0) {
        return best;
    }
    // No Z path (1x1 box): L paths, vertical-first wins ties.
    return hvhCost(s, t, s.x, adj) <= hvhCost(s, t, t.x, adj) ? -2 : -3;
}

std::vector<Point> Router::buildChoice(const Net &net, int code) const {
    std::vector<Point> path;
    buildChoiceInto(net, code, path);
    return path;
}

void Router::buildChoiceInto(const Net &net, int code, std::vector<Point> &out) const {
    const Point &s = net.src;
    const Point &t = net.dst;
    if (code == -1 || code == -2) {
        buildZShapeInto(s, t, true, s.x, out);
        return;
    }
    if (code == -3) {
        buildZShapeInto(s, t, true, t.x, out);
        return;
    }
    const int nH = std::abs(t.x - s.x) - 1;
    if (code < nH) {
        buildZShapeInto(s, t, true, s.x + (t.x >= s.x ? (code + 1) : -(code + 1)), out);
        return;
    }
    const int off = code - nH + 1;
    buildZShapeInto(s, t, false, s.y + (t.y >= s.y ? off : -off), out);
}

// The original sequential selection (build every candidate, pathCost it);
// used only by --check as the reference.
std::vector<Point> Router::referencePath(const Net &net) const {
    if (net.src.x == net.dst.x || net.src.y == net.dst.y) {
        return buildZShape(net.src, net.dst, true, net.src.x);
    }
    std::vector<Point> best;
    double bestCost = std::numeric_limits<double>::infinity();
    for (bool horizOuter : {true, false}) {
        const int start = horizOuter ? net.src.x : net.src.y;
        const int end = horizOuter ? net.dst.x : net.dst.y;
        const int distance = std::abs(end - start);
        for (int offset = 1; offset < distance; ++offset) {
            const int split = start + (end >= start ? offset : -offset);
            auto candidate = buildZShape(net.src, net.dst, horizOuter, split);
            const double cost = pathCost(candidate);
            if (cost < bestCost) {
                bestCost = cost;
                best = std::move(candidate);
            }
        }
    }
    if (best.empty()) {
        auto verticalFirst = buildZShape(net.src, net.dst, true, net.src.x);
        auto horizontalFirst = buildZShape(net.src, net.dst, true, net.dst.x);
        if (pathCost(verticalFirst) <= pathCost(horizontalFirst)) {
            return verticalFirst;
        }
        return horizontalFirst;
    }
    return best;
}

static bool samePath(const std::vector<Point> &a, const std::vector<Point> &b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].x != b[i].x || a[i].y != b[i].y) {
            return false;
        }
    }
    return true;
}

std::vector<Point> Router::bestZShapePath(const Net &net) const {
    // straight line
    if (net.src.x == net.dst.x || net.src.y == net.dst.y) {
        return buildZShape(net.src, net.dst, true, net.src.x);
    }

    const int W = std::abs(net.dst.x - net.src.x);
    const int H = std::abs(net.dst.y - net.src.y);
    ZJob job;
    job.router = this;
    job.src = net.src;
    job.dst = net.dst;
    job.nH = std::max(0, W - 1);
    job.n = job.nH + std::max(0, H - 1);

    std::vector<Point> best;
    if (job.n > 0) {
        const auto t0 = std::chrono::steady_clock::now();
        ZBest b;
        if (pool != nullptr) {
            b = pool->argmin(job, W + H);
        } else {
            for (int i = 0; i < job.n; ++i) {
                const double c = zCandidateCost(net.src, net.dst, job.nH, i);
                if (c < b.cost) {
                    b.cost = c;
                    b.idx = i;
                }
            }
        }
        zEvalMs += std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - t0).count();
        zEvalCalls += 1;
        zCandidates += job.n;

        const bool horizOuter = b.idx < job.nH;
        const int off = horizOuter ? b.idx + 1 : b.idx - job.nH + 1;
        const int split = horizOuter ? net.src.x + (net.dst.x >= net.src.x ? off : -off)
                                     : net.src.y + (net.dst.y >= net.src.y ? off : -off);
        best = buildZShape(net.src, net.dst, horizOuter, split);

        if (checkMode) {
            // Reference: the original sequential loop (build path + pathCost).
            ZBest ref;
            for (int i = 0; i < job.n; ++i) {
                const bool ho = i < job.nH;
                const int o = ho ? i + 1 : i - job.nH + 1;
                const int sp = ho ? net.src.x + (net.dst.x >= net.src.x ? o : -o)
                                  : net.src.y + (net.dst.y >= net.src.y ? o : -o);
                const double c = pathCost(buildZShape(net.src, net.dst, ho, sp));
                if (c < ref.cost) {
                    ref.cost = c;
                    ref.idx = i;
                }
            }
            if (ref.idx != b.idx || ref.cost != b.cost) {
                checkMismatches += 1;
            }
        }
    }
    if (best.empty()) {
        // no Z paths, eg. (1, 1) <-> (2, 2), try L paths.
        auto verticalFirst = buildZShape(net.src, net.dst, true, net.src.x);
        auto horizontalFirst = buildZShape(net.src, net.dst, true, net.dst.x);
        if (pathCost(verticalFirst) <= pathCost(horizontalFirst)) {
            return verticalFirst;
        }
        return horizontalFirst;
    }
    return best;
}

// ---------------------------------------------------------------------------
// ZThreadPool implementation
// ---------------------------------------------------------------------------

ZThreadPool::ZThreadPool(const PoolConfig &c) : cfg(c) {
    cfg.threads = std::max(1, std::min(cfg.threads, 255));
    cfg.chunk = std::max(1, cfg.chunk);
    cfg.grain = std::max<long long>(1, cfg.grain);
    slots.resize(cfg.threads);

    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
            if (CPU_ISSET(cpu, &set)) {
                cpus.push_back(cpu);
            }
        }
    }
    if (cfg.pin) {
        pinSelf(0);
    }
    if (cfg.threads == 1) {
        return;
    }
    if (cfg.sync == SyncMode::Barrier) {
        pthread_barrier_init(&startBarrier, nullptr, cfg.threads);
        pthread_barrier_init(&endBarrier, nullptr, cfg.threads);
    }
    workers.resize(cfg.threads - 1);
    args.resize(cfg.threads - 1);
    for (int t = 1; t < cfg.threads; ++t) {
        args[t - 1] = {this, t};
        if (pthread_create(&workers[t - 1], nullptr, &ZThreadPool::workerMain, &args[t - 1]) != 0) {
            std::cerr << "pthread_create failed\n";
            std::exit(1);
        }
    }
}

ZThreadPool::~ZThreadPool() {
    if (cfg.threads == 1) {
        return;
    }
    if (cfg.sync == SyncMode::Barrier) {
        barrierExit = true;
        pthread_barrier_wait(&startBarrier);
    } else {
        ctrl.store(((++epoch) << 16) | kExit, std::memory_order_seq_cst);
        pthread_mutex_lock(&mtx);
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mtx);
    }
    for (pthread_t &th : workers) {
        pthread_join(th, nullptr);
    }
    if (cfg.sync == SyncMode::Barrier) {
        pthread_barrier_destroy(&startBarrier);
        pthread_barrier_destroy(&endBarrier);
    }
}

void ZThreadPool::pinSelf(int tid) {
    if (cpus.empty()) {
        return;
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpus[tid % cpus.size()], &set);
    pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
}

void ZThreadPool::setActive(bool on) {
    active.store(on, std::memory_order_relaxed);
    if (!on || cfg.threads == 1 || cfg.sync != SyncMode::Spin) {
        return;
    }
    // Wake sleeping workers with an empty job (k = 0: nobody participates) so
    // they are already spinning when the first large net arrives.
    ctrl.store((++epoch) << 16, std::memory_order_seq_cst);
    if (sleepers.load(std::memory_order_seq_cst) > 0) {
        pthread_mutex_lock(&mtx);
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mtx);
    }
}

// Keeps the pool's workers spinning for the lifetime of a Z-shape stage.
class ZPoolActive {
  public:
    explicit ZPoolActive(ZThreadPool *p) : pool(p) {
        if (pool) pool->setActive(true);
    }
    ~ZPoolActive() {
        if (pool) pool->setActive(false);
    }
    ZPoolActive(const ZPoolActive &) = delete;
    ZPoolActive &operator=(const ZPoolActive &) = delete;

  private:
    ZThreadPool *pool;
};

void *ZThreadPool::workerMain(void *arg) {
    auto *a = static_cast<WorkerArg *>(arg);
    a->pool->workerLoop(a->tid);
    return nullptr;
}

// Spin for a while (cheap wake-up between consecutive large nets), then sleep
// on a condition variable so idle workers do not burn the cores during the
// long sequential stages (maze routing, wirelength optimization).
std::uint64_t ZThreadPool::waitForCtrl(std::uint64_t seen) {
    for (long long i = 0;; ++i) {
        std::uint64_t c = ctrl.load(std::memory_order_acquire);
        if (c != seen) {
            return c;
        }
        const long long limit =
            active.load(std::memory_order_relaxed) ? cfg.activeSpin : cfg.spinLimit;
        if (limit >= 0 && i >= limit) {
            break;
        }
        cpuRelax();
    }
    pthread_mutex_lock(&mtx);
    sleepers.fetch_add(1, std::memory_order_seq_cst);
    std::uint64_t c;
    while ((c = ctrl.load(std::memory_order_seq_cst)) == seen) {
        pthread_cond_wait(&cv, &mtx);
    }
    sleepers.fetch_sub(1, std::memory_order_relaxed);
    pthread_mutex_unlock(&mtx);
    return c;
}

void ZThreadPool::workerLoop(int tid) {
    if (cfg.pin) {
        pinSelf(tid);
    }
    if (cfg.sync == SyncMode::Barrier) {
        for (;;) {
            pthread_barrier_wait(&startBarrier);
            if (barrierExit) {
                return;
            }
            if (tid < barrierK) {
                runShare(tid, barrierK);
            }
            pthread_barrier_wait(&endBarrier);
        }
    }
    std::uint64_t seen = 0;
    for (;;) {
        const std::uint64_t c = waitForCtrl(seen);
        seen = c;
        const int k = static_cast<int>(c & 0xFFFF);
        if (k == static_cast<int>(kExit)) {
            return;
        }
        // Non-participants must not touch the job: the main thread does not
        // wait for them and may already be publishing the next one.
        if (tid >= k) {
            continue;
        }
        runShare(tid, k);
        done.fetch_add(1, std::memory_order_release);
    }
}

// Evaluate this thread's share of the candidates and store its local best.
void ZThreadPool::runShare(int tid, int k) {
    if (task != nullptr) {
        task(taskCtx, tid, k);
        return;
    }
    const ZJob &j = *job;
    const Router &r = *j.router;
    ZBest best;
    auto eval = [&](int i) {
        const double c = r.zCandidateCost(j.src, j.dst, j.nH, i);
        if (zBetter(c, i, best)) {
            best.cost = c;
            best.idx = i;
        }
    };
    switch (cfg.sched) {
    case Sched::Static: {
        const int lo = static_cast<int>(static_cast<long long>(j.n) * tid / k);
        const int hi = static_cast<int>(static_cast<long long>(j.n) * (tid + 1) / k);
        for (int i = lo; i < hi; ++i) eval(i);
        break;
    }
    case Sched::Cyclic:
        for (int i = tid; i < j.n; i += k) eval(i);
        break;
    case Sched::Dynamic:
        for (;;) {
            const int lo = nextIdx.fetch_add(cfg.chunk, std::memory_order_relaxed);
            if (lo >= j.n) {
                break;
            }
            const int hi = std::min(j.n, lo + cfg.chunk);
            for (int i = lo; i < hi; ++i) eval(i);
        }
        break;
    }
    slots[tid].best = best;
}

int ZThreadPool::teamFor(long long work, int n) const {
    // One thread per `grain` edge evaluations, at most one per candidate.
    // Outside the Z-shape stages the workers are asleep; waking them costs
    // more than a typical net, so evaluate there on the calling thread.
    if (cfg.threads == 1 ||
        (cfg.sync == SyncMode::Spin && !active.load(std::memory_order_relaxed))) {
        return 1;
    }
    long long kk = std::min<long long>(work / cfg.grain, cfg.threads);
    kk = std::min<long long>(kk, n);
    return static_cast<int>(std::max<long long>(1, kk));
}

void ZThreadPool::dispatch(int k) {
    if (cfg.sync == SyncMode::Barrier) {
        barrierK = k;
        const int own = prof::sw(prof::Sync);
        pthread_barrier_wait(&startBarrier); // publishes job/task/barrierK
        prof::sw(own);
        runShare(0, k);
        prof::sw(prof::Sync);
        pthread_barrier_wait(&endBarrier); // all shares done
        prof::sw(own);
        return;
    }
    const int own = prof::sw(prof::Sync);
    done.store(0, std::memory_order_relaxed);
    ctrl.store(((++epoch) << 16) | static_cast<std::uint64_t>(k), std::memory_order_seq_cst);
    if (sleepers.load(std::memory_order_seq_cst) > 0) {
        pthread_mutex_lock(&mtx);
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mtx);
    }
    prof::sw(own); // the caller's own share counts as the caller's work
    runShare(0, k);
    prof::sw(prof::Sync);
    while (done.load(std::memory_order_acquire) != k - 1) {
        cpuRelax();
    }
    prof::sw(own);
}

void ZThreadPool::run(TaskFn fn, void *ctx) {
    if (cfg.threads == 1) {
        fn(ctx, 0, 1);
        return;
    }
    task = fn;
    taskCtx = ctx;
    dispatch(cfg.threads);
    task = nullptr;
    taskCtx = nullptr;
}

ZBest ZThreadPool::argmin(const ZJob &j, int pathLen) {
    const long long work = static_cast<long long>(j.n) * pathLen;
    const int k = teamFor(work, j.n);
    if (k == 1) {
        // Small net: plain sequential loop on the calling thread.
        ++serialCalls;
        serialWork += work;
        const Router &r = *j.router;
        ZBest best;
        for (int i = 0; i < j.n; ++i) {
            const double c = r.zCandidateCost(j.src, j.dst, j.nH, i);
            if (c < best.cost) {
                best.cost = c;
                best.idx = i;
            }
        }
        return best;
    }
    job = &j;
    prof::count(prof::BigNets);
    ++parallelCalls;
    threadsUsedSum += k;
    parallelWork += work;
    const auto t0 = std::chrono::steady_clock::now();
    nextIdx.store(0, std::memory_order_relaxed);
    dispatch(k);

    ZBest best = slots[0].best;
    for (int t = 1; t < k; ++t) {
        const ZBest &b = slots[t].best;
        if (b.idx >= 0 && zBetter(b.cost, b.idx, best)) {
            best = b;
        }
    }
    parallelMs += std::chrono::duration<double, std::milli>(
                      std::chrono::steady_clock::now() - t0).count();
    return best;
}

std::vector<Segment> Router::compressPath(const std::vector<Point> &pts) {
    std::vector<Segment> segments;
    compressPathInto(pts, segments);
    return segments;
}

void Router::compressPathInto(const std::vector<Point> &pts, std::vector<Segment> &segments) {
    segments.clear();
    if (pts.size() < 2) {
        return;
    }
    Segment current{pts[0], pts[1]};
    for (std::size_t i = 2; i < pts.size(); ++i) {
        Point prev = current.b;
        Point next = pts[i];
        bool sameDir = (current.a.x == current.b.x && prev.x == next.x) ||
                       (current.a.y == current.b.y && prev.y == next.y);
        if (sameDir) {
            current.b = next;
        } else {
            segments.push_back(current);
            current = {prev, next};
        }
    }
    segments.push_back(current);
}

int Router::pathLength(const std::vector<Point> &pts) {
    int len = 0;
    for (std::size_t i = 1; i < pts.size(); ++i) {
        len += std::abs(pts[i].x - pts[i - 1].x) + std::abs(pts[i].y - pts[i - 1].y);
    }
    return len;
}

void Router::addUsage(const std::vector<Point> &path, int delta) {
    for (std::size_t i = 1; i < path.size(); ++i) {
        const Point &a = path[i - 1];
        const Point &b = path[i];
        if (a.x == b.x) {
            int y = std::min(a.y, b.y);
            if (y >= 0 && y < static_cast<int>(vUsage.size()) && a.x >= 0 &&
                a.x < static_cast<int>(vUsage[y].size())) {
                vUsage[y][a.x] += delta;
            }
        } else if (a.y == b.y) {
            int x = std::min(a.x, b.x);
            if (a.y >= 0 && a.y < static_cast<int>(hUsage.size()) && x >= 0 &&
                x < static_cast<int>(hUsage[a.y].size())) {
                hUsage[a.y][x] += delta;
            }
        }
    }
}

std::unordered_set<EdgeKey, EdgeHash> Router::collectOverflowEdges() const {
    std::unordered_set<EdgeKey, EdgeHash> over;
    for (int y = 0; y < static_cast<int>(hUsage.size()); ++y) {
        for (int x = 0; x < static_cast<int>(hUsage[y].size()); ++x) {
            if (hUsage[y][x] > hCapacity) {
                over.insert({x, y, true});
            }
        }
    }
    for (int y = 0; y < static_cast<int>(vUsage.size()); ++y) {
        for (int x = 0; x < static_cast<int>(vUsage[y].size()); ++x) {
            if (vUsage[y][x] > vCapacity) {
                over.insert({x, y, false});
            }
        }
    }
    return over;
}

// Update history for edges that are currently over capacity.
void Router::updateHistory() {
    for (int y = 0; y < static_cast<int>(hUsage.size()); ++y) {
        for (int x = 0; x < static_cast<int>(hUsage[y].size()); ++x) {
            if (hUsage[y][x] > hCapacity) {
                hHistory[y][x] += hUsage[y][x] - hCapacity;
            }
        }
    }
    for (int y = 0; y < static_cast<int>(vUsage.size()); ++y) {
        for (int x = 0; x < static_cast<int>(vUsage[y].size()); ++x) {
            if (vUsage[y][x] > vCapacity) {
                vHistory[y][x] += vUsage[y][x] - vCapacity;
            }
        }
    }
}

bool Router::usesOverflow(const Net &net, const std::unordered_set<EdgeKey, EdgeHash> &over) const {
    if (over.empty()) {
        return false;
    }
    for (std::size_t i = 1; i < net.path.size(); ++i) {
        const Point &a = net.path[i - 1];
        const Point &b = net.path[i];
        if (a.x == b.x) {
            EdgeKey key{a.x, std::min(a.y, b.y), false};
            if (over.find(key) != over.end()) {
                return true;
            }
        } else if (a.y == b.y) {
            EdgeKey key{std::min(a.x, b.x), a.y, true};
            if (over.find(key) != over.end()) {
                return true;
            }
        }
    }
    return false;
}

std::vector<Point> Router::routeAStar(const Point &start, const Point &goal, double overflowWeight,
                                      double congestionWeight) const {
    auto inBounds = [&](int x, int y) {
        return x >= 0 && x < width && y >= 0 && y < height;
    };

    struct Node {
        double f = 0.0;
        int idx = 0;
        double g = 0.0;
    };
    auto cmp = [](const Node &a, const Node &b) { return a.f > b.f; };

    int total = width * height;
    std::vector<double> gScore(total, std::numeric_limits<double>::infinity());
    std::vector<int> parent(total, -1);

    auto encode = [&](int x, int y) { return y * width + x; };
    auto decode = [&](int idx) { return Point{idx % width, idx / width}; };

    std::priority_queue<Node, std::vector<Node>, decltype(cmp)> open(cmp);
    int startIdx = encode(start.x, start.y);
    int goalIdx = encode(goal.x, goal.y);
    gScore[startIdx] = 0.0;
    double h0 = static_cast<double>(manhattan(start, goal));
    open.push({h0, startIdx, 0.0});

    const int dx[4] = {1, -1, 0, 0};
    const int dy[4] = {0, 0, 1, -1};

    while (!open.empty()) {
        Node cur = open.top();
        open.pop();
        if (cur.idx == goalIdx) {
            break;
        }
        if (cur.g > gScore[cur.idx]) {
            continue;
        }
        Point p = decode(cur.idx);
        for (int dir = 0; dir < 4; ++dir) {
            int nx = p.x + dx[dir];
            int ny = p.y + dy[dir];
            if (!inBounds(nx, ny)) {
                continue;
            }
            bool horizontal = (dy[dir] == 0);
            int usage = 0;
            int cap = horizontal ? hCapacity : vCapacity;
            int history = 0;
            if (horizontal) {
                int x = std::min(p.x, nx);
                usage = hUsage[p.y][x];
                history = hHistory[p.y][x];
            } else {
                int y = std::min(p.y, ny);
                usage = vUsage[y][p.x];
                history = vHistory[y][p.x];
            }
            int futureUsage = usage + 1;
            double congestion = static_cast<double>(futureUsage) / static_cast<double>(cap);
            double overflow = std::max(0, futureUsage - cap);
            double historyCost = static_cast<double>(history) * 0.5;
            double stepCost =
                1.0 + congestionWeight * congestion + overflowWeight * overflow + historyCost;

            int nIdx = encode(nx, ny);
            double tentativeG = cur.g + stepCost;
            if (tentativeG + 1e-9 < gScore[nIdx]) {
                gScore[nIdx] = tentativeG;
                parent[nIdx] = cur.idx;
                double h = static_cast<double>(manhattan(Point{nx, ny}, goal));
                open.push({tentativeG + h, nIdx, tentativeG});
            }
        }
    }

    if (parent[goalIdx] == -1 && startIdx != goalIdx) {
        return {};
    }

    std::vector<Point> path;
    int cur = goalIdx;
    path.push_back(goal);
    while (cur != startIdx) {
        cur = parent[cur];
        if (cur < 0) {
            return {};
        }
        path.push_back(decode(cur));
    }
    std::reverse(path.begin(), path.end());
    return path;
}

//BFS
std::vector<Point> Router::shortestPathNoOverflow(const Point &start, const Point &goal) const {
    auto inBounds = [&](int x, int y) {
        return x >= 0 && x < width && y >= 0 && y < height;
    };
    int total = width * height;
    std::vector<int> parent(total, -1);
    auto encode = [&](int x, int y) { return y * width + x; };
    auto decode = [&](int idx) { return Point{idx % width, idx / width}; };
    std::queue<int> q;
    int sIdx = encode(start.x, start.y);
    int gIdx = encode(goal.x, goal.y);
    parent[sIdx] = sIdx;
    q.push(sIdx);
    const int dx[4] = {1, -1, 0, 0};
    const int dy[4] = {0, 0, 1, -1};
    while (!q.empty()) {
        int cur = q.front();
        q.pop();
        if (cur == gIdx) {
            break;
        }
        Point p = decode(cur);
        for (int dir = 0; dir < 4; ++dir) {
            int nx = p.x + dx[dir];
            int ny = p.y + dy[dir];
            if (!inBounds(nx, ny)) {
                continue;
            }
            bool horizontal = (dy[dir] == 0);
            int usage = 0;
            int cap = horizontal ? hCapacity : vCapacity;
            if (horizontal) {
                int x = std::min(p.x, nx);
                usage = hUsage[p.y][x];
            } else {
                int y = std::min(p.y, ny);
                usage = vUsage[y][p.x];
            }
            if (usage + 1 > cap) {
                continue;
            }
            int nIdx = encode(nx, ny);
            if (parent[nIdx] == -1) {
                parent[nIdx] = cur;
                q.push(nIdx);
            }
        }
    }
    if (parent[gIdx] == -1) {
        return {};
    }
    std::vector<Point> path;
    int cur = gIdx;
    path.push_back(goal);
    while (cur != sIdx) {
        cur = parent[cur];
        path.push_back(decode(cur));
    }
    std::reverse(path.begin(), path.end());
    return path;
}

// ---------------------------------------------------------------------------
// Speculative inter-net batching (exact).
//
// A window of consecutive small nets is evaluated in parallel against the
// usage map as it is at the start of the window.  The main thread then
// commits them in the original order.  A Z/L candidate only uses edges inside
// the net's bounding box, so if no net committed earlier in the window changed
// an edge inside that box, the speculative choice is exactly what the
// sequential router would pick; otherwise the net is re-evaluated serially.
// During rerouting the net's own old path is subtracted (SegAdj), mirroring
// the rip-up the sequential router does before evaluating it.
// ---------------------------------------------------------------------------

void Router::newStampWindow() {
    if (hRowStamp.empty()) {
        hStamp.assign(static_cast<std::size_t>(height) * std::max(0, width - 1), 0);
        vStamp.assign(static_cast<std::size_t>(std::max(0, height - 1)) * width, 0);
        hRowStamp.assign(height, 0);
        vColStamp.assign(width, 0);
    }
    if (++stamp == 0) { // wrapped: clear and restart
        std::fill(hStamp.begin(), hStamp.end(), 0);
        std::fill(vStamp.begin(), vStamp.end(), 0);
        std::fill(hRowStamp.begin(), hRowStamp.end(), 0);
        std::fill(vColStamp.begin(), vColStamp.end(), 0);
        stamp = 1;
    }
}

void Router::markPath(const std::vector<Point> &path) {
    for (std::size_t i = 1; i < path.size(); ++i) {
        const Point &a = path[i - 1];
        const Point &b = path[i];
        if (a.y == b.y) {
            const int x = std::min(a.x, b.x);
            hStamp[static_cast<std::size_t>(a.y) * (width - 1) + x] = stamp;
            hRowStamp[a.y] = stamp;
        } else {
            const int y = std::min(a.y, b.y);
            vStamp[static_cast<std::size_t>(y) * width + a.x] = stamp;
            vColStamp[a.x] = stamp;
        }
    }
}

bool Router::bboxDirty(const Net &net) const {
    const int x0 = std::min(net.src.x, net.dst.x), x1 = std::max(net.src.x, net.dst.x);
    const int y0 = std::min(net.src.y, net.dst.y), y1 = std::max(net.src.y, net.dst.y);
    for (int y = y0; y <= y1; ++y) {
        if (hRowStamp[y] != stamp) continue;
        const std::uint32_t *row = &hStamp[static_cast<std::size_t>(y) * (width - 1)];
        for (int x = x0; x < x1; ++x) {
            if (row[x] == stamp) return true;
        }
    }
    for (int x = x0; x <= x1; ++x) {
        if (vColStamp[x] != stamp) continue;
        for (int y = y0; y < y1; ++y) {
            if (vStamp[static_cast<std::size_t>(y) * width + x] == stamp) return true;
        }
    }
    return false;
}

// A net large enough for intra-net parallel evaluation is not speculated;
// it ends the window and is routed on its own with the whole team.
bool Router::isBig(const Net &net) const {
    const int W = std::abs(net.dst.x - net.src.x);
    const int H = std::abs(net.dst.y - net.src.y);
    if (W == 0 || H == 0) {
        return false;
    }
    const int n = std::max(0, W - 1) + std::max(0, H - 1);
    return pool->teamFor(static_cast<long long>(n) * (W + H), n) > 1;
}

void Router::speculate(int slot, int idx, bool reroute) {
    const Net &net = nets[idx];
    SpecSlot &sp = spec[slot];
    sp.code = reroute ? chooseRoute(net, SegAdj{&net.segments}) : chooseRoute(net, NoAdj{});
    buildChoiceInto(net, sp.code, sp.path);
    compressPathInto(sp.path, sp.segments);
    sp.wirelength = pathLength(sp.path);
}

void Router::specTask(void *ctx, int, int) {
    auto *c = static_cast<SpecCtx *>(ctx);
    const int chunk = 4;
    for (;;) {
        const int lo = c->next.fetch_add(chunk, std::memory_order_relaxed);
        if (lo >= c->count) {
            return;
        }
        const int hi = std::min(c->count, lo + chunk);
        for (int i = lo; i < hi; ++i) {
            c->router->speculate(i, c->order[i], c->reroute);
        }
    }
}

void Router::routeOneSerial(int idx, bool reroute) {
    Net &net = nets[idx];
    const int prev = prof::sw(prof::Commit);
    if (reroute) {
        addUsage(net.path, -1);
    }
    prof::sw(prof::Eval); // choose the route and build its path and segments
    auto path = bestZShapePath(net);
    if (path.empty()) {
        path = net.path;
    }
    auto segments = compressPath(path);
    const int len = pathLength(path);
    prof::sw(prof::Commit);
    net.path = std::move(path);
    net.segments = std::move(segments);
    net.wirelength = len;
    addUsage(net.path, 1);
    prof::sw(prev);
}

// Route (reroute = rip up first) the nets in `order`, one after another.
void Router::routeSequence(const std::vector<int> &order, bool reroute) {
    const bool speculative = pool != nullptr && pool->threads() > 1 && batch > 1;
    const std::size_t N = order.size();
    prof::count(prof::Nets, static_cast<long long>(N));
    if (!speculative) {
        for (int idx : order) {
            routeOneSerial(idx, reroute);
        }
        return;
    }
    if (spec.size() < static_cast<std::size_t>(batch)) {
        spec.resize(batch);
    }
    std::size_t p = 0;
    while (p < N) {
        if (isBig(nets[order[p]])) {
            const auto tb = std::chrono::steady_clock::now();
            routeOneSerial(order[p], reroute);
            bigNetMs += std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - tb).count();
            ++p;
            continue;
        }
        std::size_t q = p;
        while (q < N && q - p < static_cast<std::size_t>(batch) && !isBig(nets[order[q]])) {
            ++q;
        }
        const int cnt = static_cast<int>(q - p);
        if (cnt == 1) {
            routeOneSerial(order[p], reroute);
            ++p;
            continue;
        }

        // Phase 1 (parallel): choose and build every net of the window.
        SpecCtx ctx{this, order.data() + p, cnt, reroute};
        const auto t1 = std::chrono::steady_clock::now();
        prof::sw(prof::Eval);
        pool->run(&Router::specTask, &ctx);
        prof::sw(prof::Verify);
        prof::count(prof::SpecNets, cnt);
        const auto t2 = std::chrono::steady_clock::now();
        specPhase1Ms += std::chrono::duration<double, std::milli>(t2 - t1).count();
        ++specWindows;
        specNets += cnt;

        // Phase 2 (main thread): validate and commit in order.
        newStampWindow();
        for (int i = 0; i < cnt; ++i) {
            Net &net = nets[order[p + i]];
            SpecSlot &sp = spec[i];
            prof::sw(prof::Commit);
            if (reroute) {
                addUsage(net.path, -1);
            }
            prof::sw(prof::Verify);
            if (sp.code != -1 && bboxDirty(net)) {
                prof::sw(prof::Recompute);
                prof::count(prof::Conflicts);
                ++specConflicts;
                const int code = chooseRoute(net, NoAdj{});
                if (code != sp.code) {
                    ++specChanged;
                    sp.code = code;
                    buildChoiceInto(net, code, sp.path);
                    compressPathInto(sp.path, sp.segments);
                    sp.wirelength = pathLength(sp.path);
                }
            }
            if (checkMode && !samePath(referencePath(net), sp.path)) {
                ++checkMismatches;
            }
            prof::sw(prof::Commit);
            bool changed = true;
            if (reroute) {
                changed = !samePath(net.path, sp.path);
                if (changed) {
                    markPath(net.path);
                }
            }
            if (changed) {
                markPath(sp.path);
            }
            std::swap(net.path, sp.path);
            std::swap(net.segments, sp.segments);
            net.wirelength = sp.wirelength;
            addUsage(net.path, 1);
        }
        prof::sw(prof::Other);
        specPhase2Ms += std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t2).count();
        p = q;
    }
}

namespace {
struct OverflowScanCtx {
    const std::vector<Net> *nets;
    const std::unordered_set<EdgeKey, EdgeHash> *over;
    std::vector<std::vector<int>> parts;
    std::function<bool(const Net &)> test;
    std::vector<std::uint64_t> ticks; // --profile: per-thread scan time
    std::vector<long long> work;      // --profile: per-thread path edges
};
} // namespace

// Indices (ascending) of nets whose path uses an overflowed edge.  Each thread
// scans a contiguous block; concatenating the blocks keeps the serial order.
std::vector<int> Router::overflowNets(const std::unordered_set<EdgeKey, EdgeHash> &over) const {
    std::vector<int> result;
    if (pool == nullptr || pool->threads() == 1) {
        for (std::size_t i = 0; i < nets.size(); ++i) {
            if (usesOverflow(nets[i], over)) {
                result.push_back(static_cast<int>(i));
            }
        }
        return result;
    }
    const int T = pool->threads();
    OverflowScanCtx ctx{&nets, &over, std::vector<std::vector<int>>(T),
                        [&](const Net &n) { return usesOverflow(n, over); },
                        std::vector<std::uint64_t>(T), std::vector<long long>(T)};
    pool->run(
        [](void *c, int tid, int k) {
            auto *x = static_cast<OverflowScanCtx *>(c);
            const std::size_t N = x->nets->size();
            const std::size_t lo = N * tid / k, hi = N * (tid + 1) / k;
            auto &out = x->parts[tid];
            const std::uint64_t t0 = prof::on ? prof::now() : 0;
            for (std::size_t i = lo; i < hi; ++i) {
                if (x->test((*x->nets)[i])) {
                    out.push_back(static_cast<int>(i));
                }
            }
            if (prof::on) {
                x->ticks[tid] = prof::now() - t0;
                long long w = 0;
                for (std::size_t i = lo; i < hi; ++i) w += (long long)(*x->nets)[i].path.size();
                x->work[tid] = w;
            }
        },
        &ctx);
    if (prof::on) {
        double mt = 0, st = 0, mw = 0, sw = 0;
        for (int t = 0; t < T; ++t) {
            mt = std::max(mt, (double)ctx.ticks[t]);
            st += (double)ctx.ticks[t];
            mw = std::max(mw, (double)ctx.work[t]);
            sw += (double)ctx.work[t];
        }
        prof::scanMaxT[prof::stage] += mt;
        prof::scanMeanT[prof::stage] += st / T;
        prof::scanMaxW[prof::stage] += mw;
        prof::scanMeanW[prof::stage] += sw / T;
    }
    for (auto &part : ctx.parts) {
        result.insert(result.end(), part.begin(), part.end());
    }
    return result;
}

void Router::initialRoute() {
    StageTimer timer("Initial Z-shape routing");
    ZPoolActive spinning(pool);
    prof::StageScope profStage(0);
    std::vector<int> order(nets.size());
    for (std::size_t i = 0; i < nets.size(); ++i) {
        order[i] = static_cast<int>(i);
    }
    std::sort(order.begin(), order.end(), [&](int lhs, int rhs) {
        return nets[lhs].manhattan > nets[rhs].manhattan;
    });

    routeSequence(order, /*reroute=*/false);
    std::cout << "[Z-eval] cumulative after initial route: " << zEvalMs << " ms\n";
}

void Router::rerouteZShape(int rounds) {
    StageTimer timer("Z-shape routing total");
    ZPoolActive spinning(pool);
    prof::StageScope profStage(1);
    for (int r = 0; r < rounds; ++r) {
        prof::sw(prof::ScanEdges); // overflowed edges: a serial pass over the grid
        auto over = collectOverflowEdges();
        prof::sw(prof::Other);
        if (over.empty()) {
            return;
        }
        StageTimer roundTimer("Z-shape round " + std::to_string(r + 1));
        prof::sw(prof::ScanNets); // nets crossing them: parallel over the nets
        std::vector<int> candidates = overflowNets(over);
        prof::sw(prof::Other);
        std::sort(candidates.begin(), candidates.end(), [&](int lhs, int rhs) {
            return nets[lhs].manhattan > nets[rhs].manhattan;
        });
        routeSequence(candidates, /*reroute=*/true);
        prof::sw(prof::ScanEdges);
        auto overCount = collectOverflowEdges().size();
        prof::sw(prof::Other);
        std::cout << "[Z-eval] cumulative after Z-shape round " << (r + 1) << ": " << zEvalMs << " ms\n";
        std::cout << "After Z-shape round " << (r + 1) << ":\n";
        std::cout << "[overflow]: " << overCount << '\n';
    }
}

void Router::mazeImprove(int rounds) {
    for (int r = 0; r < rounds; ++r) {
        StageTimer roundTimer("Maze round " + std::to_string(mazeRoundsDone + r + 1));
        auto over = collectOverflowEdges();
        std::vector<int> candidates = overflowNets(over);
        std::sort(candidates.begin(), candidates.end(), [&](int lhs, int rhs) {
            return nets[lhs].manhattan > nets[rhs].manhattan;
        });

        for (int idx : candidates) {
            Net &net = nets[idx];
            addUsage(net.path, -1);
            double roundIndex = static_cast<double>(mazeRoundsDone + r + 1);
            double overflowWeight = 80.0 + 5.0 * roundIndex;
            auto path = routeAStar(net.src, net.dst, overflowWeight, 0.3);
            if (path.empty()) {
                path = bestZShapePath(net);
            }
            net.path = path;
            net.segments = compressPath(path);
            net.wirelength = pathLength(path);
            addUsage(path, 1);
        }
        auto overCount = collectOverflowEdges().size();
        std::cout << "After maze round" << (mazeRoundsDone + r + 1) << ":\n";
        std::cout << "[overflow]: " << overCount << '\n';
        std::cout << "[wirelength]: " << totalWirelength() << '\n';
        updateHistory();
        if (overCount == 0) {
            mazeRoundsDone += (r + 1);
            return;
        }
    }
    mazeRoundsDone += rounds;
}

void Router::optimizeWirelength(int rounds) {
    StageTimer timer("Wirelength optimization total (BFS / Z-shape / A*)");
    for (int r = 0; r < rounds; ++r) {
        StageTimer roundTimer("Length optimization round " + std::to_string(r + 1));
        bool improved = false;
        std::vector<int> order(nets.size());
        for (std::size_t i = 0; i < nets.size(); ++i) {
            order[i] = static_cast<int>(i);
        }
        std::sort(order.begin(), order.end(), [&](int lhs, int rhs) {
            return nets[lhs].wirelength > nets[rhs].wirelength;
        });

        int attempts = 0;
        const int maxAttempts = 2500;
        for (int idx : order) {
            if (attempts >= maxAttempts) {
                break;
            }
            Net &net = nets[idx];
            if (net.wirelength <= net.manhattan + 1) {
                continue;
            }
            ++attempts;
            auto oldPath = net.path;
            auto oldSeg = net.segments;
            int oldLen = net.wirelength;
            addUsage(oldPath, -1);
            std::string acceptedType;
            auto attemptPath = [&](const std::vector<Point> &candidate, const char *label) -> bool {
                if (candidate.empty()) {
                    return false;
                }
                addUsage(candidate, 1);
                if (collectOverflowEdges().empty()) {
                    int newLen = pathLength(candidate);
                    if (newLen + 1 < oldLen) {
                        net.path = candidate;
                        net.segments = compressPath(candidate);
                        net.wirelength = newLen;
                        acceptedType = label;
                        return true;
                    }
                }
                addUsage(candidate, -1);
                return false;
            };

            bool accepted = false;
            accepted = attemptPath(shortestPathNoOverflow(net.src, net.dst), "BFS");
            
            if (!accepted) {
                accepted = attemptPath(bestZShapePath(net), "Z-shape");
            }
            if (!accepted) {
                auto path = routeAStar(net.src, net.dst, /*overflowWeight*/ 300.0,
                                       /*congestionWeight*/ 0.02);
                accepted = attemptPath(path, "A*");
            }
            if (accepted) {
                improved = true;
                //std::cout << "[length opt] net " << net.name << " accepted via "
                //          << acceptedType << ", new len: " << net.wirelength << '\n';
            } else {
                addUsage(oldPath, 1);
                net.path = oldPath;
                net.segments = oldSeg;
                net.wirelength = oldLen;
            }
        }
        std::cout << "After length opt round " << (r + 1) << ", wirelength: " << totalWirelength()
                  << '\n';
        if (!improved) {
            break;
        }
    }
}

void Router::route() {
    mazeRoundsDone = 0;
    std::cout << "Initial (Manhattan) estimate: " << manhattanTotal() << '\n';
    {
        StageTimer preTimer("Pre-routing total (initial + Z-shape reroute)");
        initialRoute();
        auto overInitial = collectOverflowEdges().size();
        std::cout << "After initial route:\n";
        std::cout << "[overflow]: " << overInitial << '\n';
        std::cout << "[wirelength]: " << totalWirelength() << '\n';
        rerouteZShape(4);
    }
    std::cout << "[Pre-routing] overflow edges=" << collectOverflowEdges().size()
              << " overflow sum=" << overflowSum() << " wirelength=" << totalWirelength() << '\n';
    if (preOnly) {
        return;
    }
    {
        StageTimer timer("Maze routing total");
        int maxMaze = 5;
        mazeImprove(maxMaze);
        // If still overflow, keep trying until limit to prevent infinite work.
        int extra = 0;
        while (!collectOverflowEdges().empty() && extra < 50) {
            mazeImprove(1);
            ++extra;
        }
    }
    auto overFinal = collectOverflowEdges().size();
    if (overFinal == 0) {
        optimizeWirelength(12);
        overFinal = collectOverflowEdges().size();
    }
    std::cout << "Final total overflow: " << overFinal << '\n';
    std::cout << "Final total wirelength: " << totalWirelength() << '\n';
}

long long Router::overflowSum() const {
    long long total = 0;
    for (const auto &row : hUsage) {
        for (int u : row) total += std::max(0, u - hCapacity);
    }
    for (const auto &row : vUsage) {
        for (int u : row) total += std::max(0, u - vCapacity);
    }
    return total;
}

std::uint64_t Router::checksum() const {
    std::uint64_t h = 1469598103934665603ULL;
    auto mix = [&](std::int64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= static_cast<std::uint64_t>((v >> (8 * i)) & 0xff);
            h *= 1099511628211ULL;
        }
    };
    for (const auto &net : nets) {
        mix(static_cast<std::int64_t>(net.path.size()));
        for (const Point &p : net.path) {
            mix(p.x);
            mix(p.y);
        }
    }
    for (const auto &row : hUsage) for (int u : row) mix(u);
    for (const auto &row : vUsage) for (int u : row) mix(u);
    return h;
}

bool Router::writeOutput(const std::string &path) {
    if (!ensureParentDirectory(path)) {
        std::cerr << "Failed to create output directory for: " << path << '\n';
        return false;
    }
    std::ofstream out(path);
    if (!out) {
        std::cerr << "Failed to open output file: " << path << '\n';
        return false;
    }
    long long totalWire = 0;
    for (const auto &net : nets) {
        totalWire += net.wirelength;
    }

    out << "Wirelength " << totalWire << '\n';
    for (const auto &net : nets) {
        out << "Net " << net.name << '\n';
        for (const auto &seg : net.segments) {
            out << "Segment " << seg.a.x << ' ' << seg.a.y << ' ' << seg.b.x << ' ' << seg.b.y
                << '\n';
        }
    }
    return true;
}

static void usage() {
    std::cerr
        << "Usage: hw4_pthread <input_file> <output_file> [options]\n"
           "  -t N            number of threads incl. main (default: CPUs in affinity mask)\n"
           "  --sched S       static | cyclic | dynamic   (default static)\n"
           "  --chunk N       chunk size for dynamic scheduling (default 8)\n"
           "  --sync M        spin | barrier               (default spin)\n"
           "  --grain N       edge evaluations per thread; nets with fewer than 2*N\n"
           "                  are evaluated serially (default 1024)\n"
           "  --spin N        pause iterations before an idle worker sleeps (default 20000)\n"
           "  --active-spin N same during the Z-shape stages (default 20000; -1 = spin\n"
           "                  until the stage ends)\n"
           "  --batch N       speculative inter-net window size; 0 = intra-net only\n"
           "                  (default 32)\n"
           "  --pin           pin threads to CPUs\n"
           "  --seq           no pool: plain sequential loop (same evaluator)\n"
           "  --pre-only      stop after the pre-routing stages (initial + Z reroute)\n"
           "  --no-output     do not write the output file\n"
           "  --profile       print a breakdown of the main thread's time in the\n"
           "                  Z-shape stages ([Profile] lines)\n"
           "  --check         also run the original sequential evaluation for every net\n"
           "                  and count winner mismatches\n";
}

int main(int argc, char **argv) {
    if (argc < 3) {
        usage();
        return 1;
    }

    PoolConfig cfg;
    {
        cpu_set_t set;
        CPU_ZERO(&set);
        cfg.threads = sched_getaffinity(0, sizeof(set), &set) == 0 ? CPU_COUNT(&set) : 1;
    }
    bool sequential = false;
    bool check = false;
    int batch = 32;
    bool preOnly = false;
    bool noOutput = false;
    bool profile = false;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                usage();
                std::exit(1);
            }
            return argv[++i];
        };
        if (a == "-t") {
            cfg.threads = std::atoi(next().c_str());
        } else if (a == "--sched") {
            const std::string s = next();
            if (s == "static") cfg.sched = Sched::Static;
            else if (s == "cyclic") cfg.sched = Sched::Cyclic;
            else if (s == "dynamic") cfg.sched = Sched::Dynamic;
            else { usage(); return 1; }
        } else if (a == "--chunk") {
            cfg.chunk = std::atoi(next().c_str());
        } else if (a == "--sync") {
            const std::string s = next();
            if (s == "spin") cfg.sync = SyncMode::Spin;
            else if (s == "barrier") cfg.sync = SyncMode::Barrier;
            else { usage(); return 1; }
        } else if (a == "--grain") {
            cfg.grain = std::atoll(next().c_str());
        } else if (a == "--spin") {
            cfg.spinLimit = std::atoll(next().c_str());
        } else if (a == "--active-spin") {
            cfg.activeSpin = std::atoll(next().c_str());
        } else if (a == "--batch") {
            batch = std::atoi(next().c_str());
        } else if (a == "--pre-only") {
            preOnly = true;
        } else if (a == "--no-output") {
            noOutput = true;
        } else if (a == "--pin") {
            cfg.pin = true;
        } else if (a == "--seq") {
            sequential = true;
        } else if (a == "--check") {
            check = true;
        } else if (a == "--profile") {
            profile = true;
        } else {
            usage();
            return 1;
        }
    }
    if (cfg.threads < 1) {
        cfg.threads = 1;
    }

    StageTimer totalTimer("Total execution");
    if (profile) {
        prof::enable();
    }

    std::unique_ptr<ZThreadPool> pool;
    if (!sequential) {
        pool = std::make_unique<ZThreadPool>(cfg);
        cfg = pool->config();
        std::cout << "[Pthread] threads=" << cfg.threads << " sched=" << schedName(cfg.sched)
                  << (cfg.sched == Sched::Dynamic ? " chunk=" + std::to_string(cfg.chunk) : "")
                  << " sync=" << (cfg.sync == SyncMode::Spin ? "spin" : "barrier")
                  << " grain=" << cfg.grain << " batch=" << batch
                  << " active-spin=" << cfg.activeSpin << (cfg.pin ? " pin" : "")
                  << '\n';
    } else {
        std::cout << "[Pthread] sequential (no pool)\n";
    }

    Router router;
    router.setPool(pool.get(), check);
    router.setBatch(batch);
    router.setPreOnly(preOnly);
    {
        StageTimer timer("Parsing and grid initialization");
        if (!router.readInput(argv[1])) {
            return 1;
        }
    }

    {
        StageTimer timer("Routing total (includes stage totals)");
        router.route();
    }

    {
        StageTimer timer("Final overflow check");
        // Check for overflow edges
        auto overflow = router.getOverflowEdges();
        if (overflow.empty()) {
            std::cout << "[Check] No overflow edges detected.\n";
        } else {
            std::cout << "[Check] Overflow edges: " << overflow.size() << '\n';
        }
    }

    {
        if (!noOutput) {
            StageTimer timer("Writing output");
            if (!router.writeOutput(argv[2])) {
                return 1;
            }
        }
    }
    {
        std::ostringstream line;
        line << "[Checksum] 0x" << std::hex << router.checksum() << '\n';
        std::cout << line.str();
    }

    {
        std::ostringstream line;
        line.setf(std::ios::fixed);
        line.precision(3);
        line << "[Z-eval] nets=" << router.zEvalCalls << " candidates=" << router.zCandidates
             << " time=" << router.zEvalMs << " ms";
        if (pool) {
            line << " | parallel nets=" << pool->parallelCalls
                 << " serial nets=" << pool->serialCalls << " avg team="
                 << (pool->parallelCalls ? static_cast<double>(pool->threadsUsedSum) /
                                               static_cast<double>(pool->parallelCalls)
                                         : 0.0)
                 << " | parallel part=" << pool->parallelMs << " ms, work par/ser="
                 << pool->parallelWork << '/' << pool->serialWork;
        }
        line << '\n';
        if (router.specWindows > 0) {
            line << "[Speculative] windows=" << router.specWindows << " nets=" << router.specNets
                 << " conflicts=" << router.specConflicts << " changed=" << router.specChanged
                 << " | phase1(par)=" << router.specPhase1Ms << " ms phase2(commit)="
                 << router.specPhase2Ms << " ms big nets=" << router.bigNetMs << " ms\n";
        }
        if (profile) {
            prof::sw(prof::Other);
            const double ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - prof::wall0).count();
            const double perMs = static_cast<double>(prof::now() - prof::tsc0) / ms;
            const char *stageNames[2] = {"initial", "reroute"};
            for (int st = 0; st < 2; ++st) {
                std::uint64_t total = 0;
                for (int c = 0; c < prof::NCat; ++c) total += prof::ticks[st][c];
                line << "[Profile] stage=" << stageNames[st]
                     << " total=" << static_cast<double>(total) / perMs;
                for (int c = 0; c < prof::NCat; ++c) {
                    line << ' ' << prof::kNames[c] << '='
                         << static_cast<double>(prof::ticks[st][c]) / perMs;
                }
                for (int c = 0; c < prof::NCnt; ++c) {
                    line << ' ' << prof::kCntNames[c] << '=' << prof::counts[st][c];
                }
                if (prof::scanMeanT[st] > 0) { // slowest thread / mean thread
                    line << " scan_imb_time=" << prof::scanMaxT[st] / prof::scanMeanT[st]
                         << " scan_imb_work=" << prof::scanMaxW[st] / prof::scanMeanW[st];
                }
                line << '\n';
            }
        }
        if (check) {
            line << "[Check] Z-shape winner mismatches vs sequential: " << router.checkMismatches
                 << '\n';
        }
        std::cout << line.str();
    }

    return (check && router.checkMismatches != 0) ? 2 : 0;
}
