#include "MazeRouter.hpp"
#include <cmath>
#include <limits>
#include <algorithm>
#include <tuple>

using namespace std;

namespace {
    uint32_t g_rand_ord = 0;
}

MazeRouter::MazeRouter(const GridGraph& g, const Point& s, const Point& t, const Box& box, double h_w)
    : grid(g), f(s), t(t), w(box.width()), h(box.height()), lx(box.lx), ly(box.ly), hx(box.hx), hy(box.hy), h_weight(h_w), table(box) {
    }

void MazeRouter::route(bool postRoute) {
    static constexpr int dx[4] = {+1, -1,  0,  0};
    static constexpr int dy[4] = { 0,  0, +1, -1};
    while(!pq.empty()) pq.pop();
    table.reset();
    table.g(f.x, f.y) = 0.0;
    pq.push(PQNode{0.0 + heuristic(f), g_rand_ord, table.pos2idx(f)});
    g_rand_ord += 0x9e3779b9;
    double cur_cost, cur_g;
    int idx;
    while(!pq.empty()){
        auto top = pq.top(); pq.pop();
        cur_cost = top.fcost;
        idx = top.idx;
        if(table.g(idx) + heuristic(table.idx2pos(idx)) < cur_cost){
            continue; //stale entry
        }
        Point p = table.idx2pos(idx);
        cur_g = table.g(idx);
        if(p.x == t.x && p.y == t.y){
            break; //reached goal
        }
        //explore neighbors
        /*vector<Point> neighbors = {
            Point(p.x + 1, p.y),
            Point(p.x - 1, p.y),
            Point(p.x, p.y + 1),
            Point(p.x, p.y - 1)
        };*/
        for(int d=0;d<4;d++){
            Point np{p.x + dx[d], p.y + dy[d]};
            if(!isValidPoint(np)) continue;
            // cout<<"p: ("<<p.x<<","<<p.y<<") -> np: ("<<np.x<<","<<np.y<<")"<<endl;
            const Edge& e = grid.getEdge( (np.x == p.x) ? p.x : min(p.x, np.x),
                                    (np.y == p.y) ? p.y : min(p.y, np.y),
                                    (np.y == p.y) ? true : false);
            if(postRoute && e.demand + 1 > e.cap){
                continue; //skip overflow edge in post route
            }
            double ng = cur_g + e.cost;
            // cout<<"edge cost: "<<e.cost<<", ng: "<<ng<<endl;
            int nidx = table.pos2idx(np);
            if(ng < table.g(nidx)){
                table.g(nidx) = ng;
                table.parent(nidx) = p;
                pq.push(PQNode{ng + heuristic(np), g_rand_ord, nidx});
                g_rand_ord += 0x9e3779b9;
            }
        }
    }
}

double MazeRouter::getGoalCost() const {
    int t_idx = table.pos2idx(t);
    return table.g(t_idx);
}

void MazeRouter::buildPath(std::vector<RPoint>& path) {
    path.clear();
    path.reserve(w + h);
    Point curr = t;
    
    while(!(curr.x == f.x && curr.y == f.y)) {
        int idx = table.pos2idx(curr);
        Point parent = table.parent(idx);
        
        if(parent.x == -1 && parent.y == -1) {
            // No path found
            path.clear();
            return;
        }
        path.emplace_back(RPoint(curr, parent));
        curr = parent;
    }
}
