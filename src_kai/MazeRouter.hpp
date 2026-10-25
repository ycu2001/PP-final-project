#pragma once
#include "gridGraph.hpp"
#include "data.hpp"

#include <vector>
#include <queue>
#include <limits>
#include <cassert>
#include <algorithm>
#include <cstdint>

class MazeRouter {
private:
    const GridGraph& grid;
    Point f,t;
    int w, h;
    int lx, ly, hx, hy;
    double h_weight;

    
    struct CellTable {
        int w, h;
        int offx, offy;          // global offset
        std::vector<double> cost;
        std::vector<Point> from;

        CellTable() : w(0), h(0), offx(0), offy(0) {}
        CellTable(const Box& box)
            : w(box.width()), h(box.height()), offx(box.lx), offy(box.ly) {
            cost.assign(w * h, std::numeric_limits<double>::infinity());
            from.assign(w * h, Point(-1, -1));
        }

        /* ---------- index helpers ---------- */
        inline int pos2idx(int x, int y) const {
            assert(x >= offx && x < offx + w);
            assert(y >= offy && y < offy + h);
            return (x - offx) + (y - offy) * w;
        }
        inline int pos2idx(const Point& p) const {
            return pos2idx(p.x, p.y);
        }
        inline Point idx2pos(int idx) const {
            assert(idx >= 0 && idx < w * h);
            int x = idx % w;
            int y = idx / w;
            return Point(x + offx, y + offy);
        }

        /* ---------- accessors ---------- */
        inline double& g(int idx) {
            return cost[idx];
        }
        inline double& g(int x, int y) {
            return cost[pos2idx(x, y)];
        }
        inline const double& g(int idx) const {
            return cost[idx];
        }
        inline Point& parent(int idx) {
            return from[idx];
        }
        inline const Point& parent(int idx) const {
            return from[idx];
        }

        inline void reset() {
            std::fill(cost.begin(), cost.end(),
                    std::numeric_limits<double>::infinity());
            std::fill(from.begin(), from.end(), Point(-1, -1));
        }
    }table;
    struct PQNode {
        double fcost;
        uint32_t rand_ord;
        int idx;
    };
    struct PQCmp {
        bool operator()(const PQNode& a, const PQNode& b) const {
            if (a.fcost != b.fcost) return a.fcost > b.fcost;      //small first
            if (a.rand_ord != b.rand_ord) return a.rand_ord > b.rand_ord;
            return a.idx > b.idx;
        }
    };
    std::priority_queue<PQNode, std::vector<PQNode>, PQCmp> pq;
    double heuristic(const Point& p) const {
        return (std::abs(p.x - t.x) + std::abs(p.y - t.y))* h_weight;
    }
    bool isValidPoint(const Point& p) const {
        return (p.x >= lx && p.x <= hx && p.y >= ly && p.y <= hy);
    }
public:
    MazeRouter(const GridGraph& g, const Point& s, const Point& t, const Box& box, double h_w=1.0);
    void route(bool postRoute=false); //if postroute, skip every overflow edge
    double getGoalCost() const;
    void buildPath(std::vector<RPoint>& path);
};