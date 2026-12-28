#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iomanip>
#include <limits>
#include <chrono>
#include <queue>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>
#include <mpi.h>

// Wall-clock timings include work, checks, and logging within each scope.
// Stage totals include their per-round timings; do not add both together.
class StageTimer {
  public:
    explicit StageTimer(std::string label, bool enabled = true)
        : label(std::move(label)), start(std::chrono::steady_clock::now()), enabled(enabled) {}
    ~StageTimer() {
        if (!enabled) {
            return;
        }
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - start).count();
        print(label, ms);
    }

    static void print(const std::string &label, double ms) {
        std::ostringstream line;
        line.setf(std::ios::fixed);
        line.precision(3);
        line << "[Time analys] " << label << ": " << ms << " ms\n";
        std::cout << line.str();
    }

  private:
    std::string label;
    std::chrono::steady_clock::time_point start;
    bool enabled;
};

static bool ensureParentDirectory(const std::string &file) {
    const auto parent = std::filesystem::path(file).parent_path();
    if (parent.empty()) {
        return true;
    }
    std::error_code error;
    std::filesystem::create_directories(parent, error);
    return !error;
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

// Only candidate-selection collectives count toward Z-shape overhead.
struct CollectiveStats {
    double seconds = 0;
    long long calls = 0;
};

class Router {
  public:
    enum class Schedule { cyclic, block, adaptive };
    Router(int rank, int rankCount, Schedule schedule, CollectiveStats &stats)
        : rank(rank), rankCount(rankCount), schedule(schedule), stats(stats) {}
    bool readInput(const std::string &path);
    void route();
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
    const int rank;
    const int rankCount;
    const Schedule schedule;
    CollectiveStats &stats;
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

    // Routing helpers
    void initUsage();
    static int manhattan(const Point &a, const Point &b);
    std::vector<Point> buildZShape(const Point &a, const Point &b, bool horizOuter,
                                   int split) const;
    double pathCost(const std::vector<Point> &path) const;
    std::vector<Point> bestZShapePath(const Net &net, bool useMpi = false) const;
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
    std::chrono::duration<double, std::milli> mazeZShapeTime{0};
    std::chrono::duration<double, std::milli> wirelengthZShapeTime{0};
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
    return path;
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

std::vector<Point> Router::bestZShapePath(const Net &net, bool useMpi) const {
    if (net.src.x == net.dst.x || net.src.y == net.dst.y) {
        return buildZShape(net.src, net.dst, true, net.src.x);
    }

    const int horizontalCount = std::abs(net.dst.x - net.src.x) - 1;
    const int verticalCount = std::abs(net.dst.y - net.src.y) - 1;
    const int candidateCount = horizontalCount + verticalCount;
    if (candidateCount == 0) {
        // Diagonally adjacent pins have no interior split. Try both L paths.
        auto verticalFirst = buildZShape(net.src, net.dst, true, net.src.x);
        auto horizontalFirst = buildZShape(net.src, net.dst, true, net.dst.x);
        if (pathCost(verticalFirst) <= pathCost(horizontalFirst)) {
            return verticalFirst;
        }
        return horizontalFirst;
    }

    // Keep the original ordering: horizontal outer legs first, then vertical.
    const auto buildCandidate = [&](int index) {
        const bool horizOuter = index < horizontalCount;
        const int offset = (horizOuter ? index : index - horizontalCount) + 1;
        const int start = horizOuter ? net.src.x : net.src.y;
        const int end = horizOuter ? net.dst.x : net.dst.y;
        const int split = start + (end > start ? offset : -offset);
        return buildZShape(net.src, net.dst, horizOuter, split);
    };

    // MPI_DOUBLE_INT represents a double cost paired with an int index.
    struct CandidateScore {
        double cost;
        int index;
    };
    CandidateScore localBest{std::numeric_limits<double>::infinity(),
                             std::numeric_limits<int>::max()};
    const bool parallel = useMpi && rankCount > 1 && candidateCount > 1 &&
                          (schedule != Schedule::adaptive || candidateCount / rankCount >= 2);
    int first = parallel ? rank : 0;
    int limit = candidateCount;
    int stride = parallel ? rankCount : 1;
    if (parallel && schedule == Schedule::block) {
        const int perRank = candidateCount / rankCount;
        const int extra = candidateCount % rankCount;
        first = rank * perRank + std::min(rank, extra);
        limit = first + perRank + (rank < extra);
        stride = 1;
    }
    std::vector<Point> bestPath;
    for (int index = first; index < limit; index += stride) {
        auto candidate = buildCandidate(index);
        const double cost = pathCost(candidate);
        if (cost < localBest.cost) {
            localBest = {cost, index};
            bestPath = std::move(candidate);
        }
    }
    if (!parallel) {
        return bestPath;
    }
    // MINLOC breaks ties by index, matching the original strict-cost comparison.
    CandidateScore globalBest{};
    const double start = MPI_Wtime();
    MPI_Allreduce(&localBest, &globalBest, 1, MPI_DOUBLE_INT, MPI_MINLOC, MPI_COMM_WORLD);
    stats.seconds += MPI_Wtime() - start;
    ++stats.calls;
    if (globalBest.index == localBest.index) {
        return bestPath;
    }
    return buildCandidate(globalBest.index);
}

std::vector<Segment> Router::compressPath(const std::vector<Point> &pts) {
    std::vector<Segment> segments;
    if (pts.size() < 2) {
        return segments;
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
    return segments;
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

void Router::initialRoute() {
    StageTimer timer("Initial Z-shape routing", rank == 0);
    std::vector<int> order(nets.size());
    for (std::size_t i = 0; i < nets.size(); ++i) {
        order[i] = static_cast<int>(i);
    }
    std::sort(order.begin(), order.end(), [&](int lhs, int rhs) {
        return nets[lhs].manhattan > nets[rhs].manhattan;
    });

    for (int idx : order) {
        Net &net = nets[idx];
        auto path = bestZShapePath(net, true);
        net.path = path;
        net.segments = compressPath(path);
        net.wirelength = pathLength(path);
        addUsage(path, 1);
    }
}

void Router::rerouteZShape(int rounds) {
    StageTimer timer("Z-shape routing total", rank == 0);
    for (int r = 0; r < rounds; ++r) {
        auto over = collectOverflowEdges();
        if (over.empty()) {
            return;
        }
        StageTimer roundTimer("Z-shape round " + std::to_string(r + 1), rank == 0);
        std::vector<int> candidates;
        for (std::size_t i = 0; i < nets.size(); ++i) {
            if (usesOverflow(nets[i], over)) {
                candidates.push_back(static_cast<int>(i));
            }
        }
        std::sort(candidates.begin(), candidates.end(), [&](int lhs, int rhs) {
            return nets[lhs].manhattan > nets[rhs].manhattan;
        });
        for (int idx : candidates) {
            Net &net = nets[idx];
            addUsage(net.path, -1);
            auto path = bestZShapePath(net, true);
            if (path.empty()) {
                path = net.path;
            }
            net.path = path;
            net.segments = compressPath(path);
            net.wirelength = pathLength(path);
            addUsage(path, 1);
        }
        if (rank == 0) {
            std::cout << "After Z-shape round " << (r + 1) << ":\n";
            std::cout << "[overflow]: " << collectOverflowEdges().size() << '\n';
        }
    }
}

void Router::mazeImprove(int rounds) {
    for (int r = 0; r < rounds; ++r) {
        StageTimer roundTimer("Maze round " + std::to_string(mazeRoundsDone + r + 1));
        auto over = collectOverflowEdges();
        std::vector<int> candidates;
        for (std::size_t i = 0; i < nets.size(); ++i) {
            if (usesOverflow(nets[i], over)) {
                candidates.push_back(static_cast<int>(i));
            }
        }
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
                const auto zShapeStart = std::chrono::steady_clock::now();
                path = bestZShapePath(net);
                mazeZShapeTime += std::chrono::steady_clock::now() - zShapeStart;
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
                const auto zShapeStart = std::chrono::steady_clock::now();
                accepted = attemptPath(bestZShapePath(net), "Z-shape");
                wirelengthZShapeTime += std::chrono::steady_clock::now() - zShapeStart;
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
    mazeZShapeTime = std::chrono::duration<double, std::milli>::zero();
    wirelengthZShapeTime = std::chrono::duration<double, std::milli>::zero();
    if (rank == 0) {
        std::cout << "Initial (Manhattan) estimate: " << manhattanTotal() << '\n';
    }
    // All ranks apply the same winning path before evaluating the next net.
    initialRoute();
    if (rank == 0) {
        std::cout << "After initial route:\n";
        std::cout << "[overflow]: " << collectOverflowEdges().size() << '\n';
        std::cout << "[wirelength]: " << totalWirelength() << '\n';
    }
    rerouteZShape(4);
    if (rank != 0) {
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
    StageTimer::print("Maze Z-shape fallback", mazeZShapeTime.count());
    StageTimer::print("Wirelength Z-shape fallback", wirelengthZShapeTime.count());
    std::cout << "Final total overflow: " << overFinal << '\n';
    std::cout << "Final total wirelength: " << totalWirelength() << '\n';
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

static int runRouter(int argc, char **argv, int rank, int rankCount, CollectiveStats &stats) {
    if (argc < 3) {
        if (rank == 0) {
            std::cerr << "Usage: main_mpi <input_file> <output_file> [cyclic|block|adaptive]\n";
        }
        return 1;
    }
    StageTimer totalTimer("Total execution", rank == 0);

    const std::string mode = argc >= 4 ? argv[3] : "cyclic";
    Router::Schedule schedule = Router::Schedule::cyclic;
    if (mode == "block") schedule = Router::Schedule::block;
    else if (mode == "adaptive") schedule = Router::Schedule::adaptive;
    else if (mode != "cyclic") {
        if (rank == 0) std::cerr << "Unknown schedule: " << mode << "\n";
        return 1;
    }
    Router router(rank, rankCount, schedule, stats);
    {
        StageTimer timer("Parsing and grid initialization", rank == 0);
        const int localOk = router.readInput(argv[1]) ? 1 : 0;
        int allOk = 0;
        MPI_Allreduce(&localOk, &allOk, 1, MPI_INT, MPI_MIN, MPI_COMM_WORLD);
        if (!allOk) {
            return 1;
        }
    }

    {
        StageTimer timer("Routing total (includes stage totals)", rank == 0);
        router.route();
    }
    if (rank != 0) {
        return 0;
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
        StageTimer timer("Writing output");
        if (!router.writeOutput(argv[2])) {
            return 1;
        }
    }

    return 0;
}

int main(int argc, char **argv) {
    MPI_Init(&argc, &argv);
    int rank = 0;
    int rankCount = 1;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &rankCount);
    CollectiveStats stats;
    int status = runRouter(argc, argv, rank, rankCount, stats);
    MPI_Bcast(&status, 1, MPI_INT, 0, MPI_COMM_WORLD);
    // Gather after all routing timers have stopped. Do not add per-net barriers.
    if (status == 0) {
        std::vector<double> seconds(rank == 0 ? rankCount : 0);
        MPI_Gather(&stats.seconds, 1, MPI_DOUBLE, seconds.data(), 1, MPI_DOUBLE,
                   0, MPI_COMM_WORLD);
        if (rank == 0) {
            // Every rank participates in the same sequence of Allreduces.
            for (int i = 0; i < rankCount; ++i) {
                std::cout << "[Z Allreduce] rank=" << i << " calls=" << stats.calls
                          << " ms=" << std::fixed << std::setprecision(6)
                          << seconds[i] * 1000.0 << '\n';
            }
        }
    }
    MPI_Finalize();
    return status;
}
