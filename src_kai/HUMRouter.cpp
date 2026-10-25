#include "HUMRouter.hpp"
#include <cmath>
#include <limits>
#include <cassert>

using namespace std;

HUMRouter::HUMRouter(const GridGraph& g, const Point& _f, const Point& _t, const Box& box, std::mt19937& _rng)
    : grid(g), f(_f), t(_t), 
      w(box.width()), h(box.height()),
      lx(box.lx), ly(box.ly), hx(box.hx), hy(box.hy), rng(_rng),
      costVF(box), costHF(box), costVT(box), costHT(box) {}

void HUMRouter::scanHori(int fx, int tx, int y, DPTable& table) {
    // cout<<"scanHori"<<endl;
    if(fx==tx) return;
    int dir = (fx < tx) ? 1 : -1;
    double acc_cost = table.cost(fx, y);
    for(int x=fx+dir; x!=tx+dir; x+=dir){
        acc_cost += grid.getEdge(min(x-dir, x), y, true).cost;
        if(acc_cost < table.cost(x, y)){
            table.cost(x, y) = acc_cost;
            table.from(x, y).clear();
            table.from(x, y).emplace_back(x - dir, y);
        }else if(acc_cost == table.cost(x, y)){
            table.from(x, y).emplace_back(x - dir, y);
        }else{
            acc_cost = table.cost(x, y);
        }
    }
}

void HUMRouter::scanVert(int fy, int ty, int x, DPTable& table) {
    // cout<<"scanVert"<<endl;
    if(fy==ty) return;
    int dir = (fy < ty) ? 1 : -1;
    double acc_cost = table.cost(x, fy);
    for(int y=fy+dir; y!=ty+dir; y+=dir){
        acc_cost += grid.getEdge(x, min(y-dir, y), false).cost;
        if(acc_cost <  table.cost(x, y)){
            table.cost(x, y) = acc_cost;
            table.from(x, y).clear();
            table.from(x, y).emplace_back(x, y - dir);
        }else if(acc_cost == table.cost(x, y)){
            table.from(x, y).emplace_back(x, y - dir);
        }else{
            acc_cost = table.cost(x, y);
        }
    }
}

void HUMRouter::DPHori(Point from, Point to, DPTable& table) {
    // cout<<"DPHori"<<endl;
    table.cost(from.x, from.y) = 0.0;
    table.from(from.x, from.y).clear();
    scanVert(ly, hy, from.x, table);
    scanVert(hy, ly, from.x, table);
    int dirx = (from.x < to.x) ? 1 : -1;
    for(int x=from.x+dirx; x!=to.x+dirx; x+=dirx){
        for(int y=ly; y<=hy; y++){
            table.cost(x, y) = table.cost(x - dirx, y) + grid.getEdge(min(x - dirx, x), y, true).cost;
            table.from(x, y).clear();
            table.from(x, y).emplace_back(x - dirx, y);
        }
        scanVert(ly, hy, x, table);
        scanVert(hy, ly, x, table);
    }
}

void HUMRouter::DPVert(Point from, Point to, DPTable& table) {
    // cout<<"DPVert"<<endl;
    table.cost(from.x, from.y) = 0.0;
    table.from(from.x, from.y).clear();
    scanHori(lx, hx, from.y, table);
    scanHori(hx, lx, from.y, table);
    int diry = (from.y < to.y) ? 1 : -1;
    for(int y=from.y+diry; y!=to.y+diry; y+=diry){
        for(int x=lx; x<=hx; x++){
            table.cost(x, y) = table.cost(x, y - diry) + grid.getEdge(x, min(y - diry, y), false).cost;
            table.from(x, y).clear();
            table.from(x, y).emplace_back(x, y - diry);
        }
        scanHori(lx, hx, y, table);
        scanHori(hx, lx, y, table);
    }
}

void HUMRouter::traceback(vector<RPoint>& path, Point m, DPTable& table) {
    int x=m.x, y=m.y;
    while(!table.from(x, y).empty()){
        auto& from_cand = table.from(x, y);
        int from_idx = (from_cand.size()==1) ? 0 : uniform_int_distribution<int>(0, from_cand.size()-1)(rng);
        Point from = from_cand[from_idx];
        assert(abs(from.x - x) + abs(from.y - y) == 1);

        path.emplace_back(RPoint(from.x, from.y, x, y));
        x = from.x;
        y = from.y;
    }
}

void HUMRouter::route() {
    Point m1(lx,ly), m2(hx,hy); // let left-bot, right top corners be m1, m2
    if(abs(f.x-t.x)>=w-1){
        DPVert(f, m1, costVF);
        DPVert(f, m2, costVF);
        DPVert(t, m1, costVT);
        DPVert(t, m2, costVT);
    }else if(abs(f.y - t.y) >= h-1){
        DPHori(f, m1, costHF);
        DPHori(f, m2, costHF);
        DPHori(t, m1, costHT);
        DPHori(t, m2, costHT);
    }else{
        DPVert(f, m1, costVF);
        DPVert(f, m2, costVF);
        DPVert(t, m1, costVT);
        DPVert(t, m2, costVT);
        DPHori(f, m1, costHF);
        DPHori(f, m2, costHF);
        DPHori(t, m1, costHT);
        DPHori(t, m2, costHT);
    }
}

void HUMRouter::buildPath(vector<RPoint>& path) {
    path.clear();
    path.reserve(w + h);
    vector<Point> cand_ms={Point(lx, ly)};
    double best_cost = calcCost(lx, ly);
    for(int y=ly; y<=hy; y++){
        for(int x=lx; x<=hx; x++){
            if(x==lx && y==ly) continue;
            double c = calcCost(x, y);
            if(c < best_cost){
                best_cost = c;
                cand_ms.clear();
                cand_ms.emplace_back(x, y);
            }else if(c == best_cost){
                cand_ms.emplace_back(x, y);
            }
        }
    }
    uniform_int_distribution<int>dist_m(0, cand_ms.size()-1);
    Point m = cand_ms[dist_m(rng)];
    uniform_int_distribution<int>fifty_percent(0,1);
    auto& fromTable = (costVF.cost(m.x, m.y) == costHF.cost(m.x, m.y)) ?
        (fifty_percent(rng) ? costVF : costHF) :
        (costVF.cost(m.x, m.y) < costHF.cost(m.x, m.y) ? costVF : costHF);
    auto& toTable = (costVT.cost(m.x, m.y) == costHT.cost(m.x, m.y)) ?
        (fifty_percent(rng) ? costVT : costHT) :
        (costVT.cost(m.x, m.y) < costHT.cost(m.x, m.y) ? costVT : costHT);
    traceback(path, m, toTable);
    traceback(path, m, fromTable);
}