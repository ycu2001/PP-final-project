#include "globalRouter.hpp"
#include "config.hpp"

#include <algorithm>
#include <cmath>
#include <cassert>
#include <iostream>

#define PRINT_ROUTE_TOTOF_MAXOF 0

using namespace std;

GlobalRouter::GlobalRouter(Data &data, mt19937 &_rng):
    W(data.W), H(data.H), V_CAP(data.V_CAP), H_CAP(data.H_CAP),
    num_nets(data.net_cnt), nets(data.nets), rng(_rng) {
    grid.init(W, H, V_CAP, H_CAP);
    for(auto &net : nets){
        net.setOrd(rng);
    }
}

void GlobalRouter::setTime(chrono::steady_clock::time_point start, double limit) {  // in seconds
    start_time = start;
    time_limit = limit;
}

bool GlobalRouter::timeOut() {
    auto now = chrono::steady_clock::now();
    double elapsed = chrono::duration<double>(now - start_time).count();
    return elapsed >= time_limit;
}

void GlobalRouter::run(){
    // Implementation of the main routing algorithm would go here
    buildTable();
    
    setStage(1);
    setCost();
    preroute(RoutingAlg::LShape);
    check_of();
    if(PRINT_ROUTE_TOTOF_MAXOF) cout<<"Lshape done, overflow "<<total_overflow<<", max_overflow "<<max_overflow<<endl;
    setCost();
    route(RoutingAlg::ZShape);
    check_of();
    if(PRINT_ROUTE_TOTOF_MAXOF) cout<<"Zshape done, overflow "<<total_overflow<<", max_overflow "<<max_overflow<<endl;
    double prev_of = total_overflow;
    setStage(8);
    buildSigTable(Config::MonotonicSigThres);
    setCost();

    for(int iter=0; iter<10; iter++){
        route(RoutingAlg::Monotonic);
        check_of();
        if(PRINT_ROUTE_TOTOF_MAXOF) cout<<"Monotonic iter "<<iter<<", overflow "<<total_overflow<<", max_overflow "<<max_overflow<<endl;
        if(prev_of <= total_overflow){
            break;
        }
        prev_of = total_overflow;
    }
    prev_of = total_overflow;
    setStage(8);
    buildSigTable(Config::AStarSigThres);
    for(int iter=0; iter<INT_MAX; iter++){
        setCost();
        route(RoutingAlg::AStar);
        check_of();
        // if(total_overflow - prev_of < Config::OFSTAGETHRESHOLD){
        //     setStage(8);
        // }
        // prev_of = total_overflow;
        if(PRINT_ROUTE_TOTOF_MAXOF) cout<<"iter "<<iter<<", overflow "<<total_overflow<<", max_overflow "<<max_overflow<<endl;
        if(total_overflow <= 0) break;
        if(timeOut()) break;
    }
    if(total_overflow <= 0 && !timeOut()){
        setStage(5);
        setCost();
        int old_wlen = total_wlen, new_wlen;
        if(PRINT_ROUTE_TOTOF_MAXOF) cout<<"post route start, wlen = " << old_wlen << endl;
        for(int iter=0; iter<4; iter++){
            postroute(iter&1);
            new_wlen = check_wlen();
            if(PRINT_ROUTE_TOTOF_MAXOF) cout<<"post route iter "<<iter<<", wlen = " << new_wlen << endl;
            old_wlen = new_wlen;
            if(new_wlen >= old_wlen) break;
            if(timeOut()) break;
        }
    }
}

void GlobalRouter::sortNets(bool assend){
    if(assend){ //hpwl ascending
        sort(nets.begin(), nets.end(),
            [](const Net &a, const Net &b){
                auto score_a = Config::SORT::w_overflow * a.overflow + Config::SORT::w_ofcost * log2(a.of_edge_cost + Config::ep);
                auto score_b = Config::SORT::w_overflow * b.overflow + Config::SORT::w_ofcost * log2(b.of_edge_cost + Config::ep);
                if(score_a != score_b){
                    return score_a > score_b;
                }
                if(a.HPWL() != b.HPWL()){
                    return a.HPWL() < b.HPWL();
                }
                if(a.BoxArea() != b.BoxArea()){
                    return a.BoxArea() < b.BoxArea();
                }
                return a.rand_ord < b.rand_ord;

            });
    }else{
        sort(nets.begin(), nets.end(),
            [](const Net &a, const Net &b){
                auto score_a = Config::SORT::w_overflow * a.overflow;
                auto score_b = Config::SORT::w_overflow * b.overflow;
                if(score_a != score_b){
                    return score_a < score_b;
                }
                if(a.HPWL() != b.HPWL()){
                    return a.HPWL() > b.HPWL();
                }
                return a.rand_ord < b.rand_ord;

            });
    }
}


//cost1 = h1 + h2 / (1 + exp(-k * overflow)) , cost1 -> table1
//cost2 = 1 + pow(history, k_2)/z , pow(history, k_2) -> table2
//cost3 = pow((demand+1.0)/cap, k_3) * (demand+1.0<=cap?1:history+1), pow((demand+1.0)/cap, k_3) -> table3, 
//0.1~1.0 step 0.01(size=91), 1.1~5.0 step 0.1(size=40), total size=131

//stage 1: cost1
//stage 2: cost1 + base_cost2 + cost2
//stage 3: cost1*w3 + history * Astar_H1
//stage 4: cost3
//stage 5: 1 if not overflow, inf if overflow (post route)
//stage 6: cost2*cost1 + base_cost2
//stage 7: ratio=(demand+1.0)/cap, alpha*<=1part + beta*overflow part
//stage 8: base(H1) + sigmoid(allow_of_overflow)*W_sigmoid + exp(history)*W_exp
void GlobalRouter::buildTable(){
    ctable1.resize(Config::COST::TableSz[0]);
    ctable2.resize(Config::COST::TableSz[1]);
    ctable3.resize(Config::COST::TableSz[2]);
    int off1 = Config::COST::Off1;
    for(int i=0; i<Config::COST::TableSz[0]; i++){
        int overflow = i - off1;
        ctable1[i] = Config::COST::H2 / (1.0 + exp(-Config::COST::K * overflow));
    }
    for(int i=0; i<Config::COST::TableSz[1]; i++){
        ctable2[i] = (pow(i, Config::COST::K2))/Config::COST::Z;
    }
    for(int i=0; i<91; i++){
        double ratio = 0.1 + 0.01 * i;
        ratio *= Config::COST::RATIO_WT;
        ctable3[i] = pow(ratio, Config::COST::K3);
    }
    for(int i=0; i<40; i++){
        double ratio = 1.1 + 0.1 * i;
        ratio *= Config::COST::RATIO_WT;
        ctable3[91 + i] = pow(ratio, Config::COST::K3);
    }
}

double GlobalRouter::cost(Edge& e){
    //wrong of_c = e.cap - e.demand
    int of_c = e.demand + 1 - e.cap;
    if(stage==1){
        int idx = of_c + Config::COST::Off1;
        if(idx<0) idx=0;
        if(idx>=Config::COST::TableSz[0]) idx=Config::COST::TableSz[0]-1;
        return Config::COST::H1 + ctable1[idx];
    }else if(stage==2){
        int idx1 = of_c + Config::COST::Off1;
        if(idx1<0) idx1=0;
        if(idx1>=Config::COST::TableSz[0]) idx1=Config::COST::TableSz[0]-1;
        int idx2 = e.history;
        if(idx2<0) idx2=0;
        if(idx2>=Config::COST::TableSz[1]) idx2=Config::COST::TableSz[1]-1;
        return ctable1[idx1] + Config::COST::base_cost2 + ctable2[idx2]; 
    }else if(stage==3){
        int idx = of_c + Config::COST::Off1;
        if(idx<0) idx=0;
        if(idx>=Config::COST::TableSz[0]) idx=Config::COST::TableSz[0]-1;
        return ctable1[idx] * Config::COST::W3 + e.history * Config::COST::Astar_H1;
    }else if(stage==4){
        double ratio = static_cast<double>(e.demand + 1.0) / static_cast<double>(e.cap);
        auto ratio_to_ctable3 = [&](double ratio) -> double {
            // clamp
            if (ratio <= 0.1)
                return ctable3[0];
            if (ratio >= 5.0)
                return ctable3.back();
            // ---------- [0.1 , 1.0] ----------
            if (ratio <= 1.0) {
                // idx in [0, 90]
                double pos = (ratio - 0.1) / 0.01;   // continuous index
                int idx = static_cast<int>(pos);

                // exact 1.0
                if (idx >= 90)
                    return ctable3[90];

                double t = pos - idx; // interpolation weight
                return ctable3[idx] * (1.0 - t) + ctable3[idx + 1] * t;
            }
            // ---------- (1.0 , 5.0] ----------
            // idx in [91, 130]
            double pos = (ratio - 1.1) / 0.1;  // 1.1 -> idx 91
            int idx = static_cast<int>(pos);

            idx = std::min(idx, 39); // avoid overflow (max idx2 = 39)
            double t = pos - idx;

            int base = 91 + idx;
            return ctable3[base] * (1.0 - t) + ctable3[base + 1] * t;
        };
        return ratio_to_ctable3(ratio) * ( (e.demand +1.0 <= e.cap) ? 0.9 : (e.reroute*weight_h +1.0) ); //weight_h = min(0.5, 0.05*iter)
    }else if(stage==5){
        //post route, skip every overflow edge
        if(e.isOverflow()){
            cout<<"in stage5 but overflow" <<endl;
            return std::numeric_limits<double>::infinity();
        }else{
            return 1.0;
        }
    }else if(stage==6){
        int idx1 = of_c + Config::COST::Off1;
        if(idx1<0) idx1=0;
        if(idx1>=Config::COST::TableSz[0]) idx1=Config::COST::TableSz[0]-1;
        int idx2 = e.history;
        if(idx2<0) idx2=0;
        if(idx2>=Config::COST::TableSz[1]) idx2=Config::COST::TableSz[1]-1;
        return ctable1[idx1] * (1 + ctable2[idx2]) + Config::COST::base_cost2; 
    }else if(stage==7){
        double ratio = (e.demand + 1.0) / e.cap;
        double base = pow(min(ratio, 3.0), 3.0); // k=2~3

        double hist_factor = 1.0;
        if (ratio > 1.0) {
            hist_factor += 0.5 * min(e.reroute, 5);
        }

        return base * hist_factor;
    }else if(stage==8){ //modified by 1, and add exp(history)
        int idx = of_c + Config::COST::Off1;
        if(idx<0) idx=0;
        if(idx>=Config::COST::TableSz[0]) idx=Config::COST::TableSz[0]-1;
        return Config::COST::H1 +  Config::COST::W_SIGMOID * sigtable[idx] + Config::COST::W_EXP * exp(Config::COST::EXP_K * e.reroute);
    }
    assert((stage >= 1 && stage <= 8) && "Invalid stage in cost calculation");
    return 1.0;
}

void GlobalRouter::buildSigTable(int of_th){
    sigtable.resize(Config::COST::TableSz[0]);
    int off1 = Config::COST::Off1;
    for(int i=0; i<Config::COST::TableSz[0]; i++){
        int overflow = i - off1;
        sigtable[i] = Config::COST::H2 / (1.0 + exp(Config::COST::SIG_K * (of_th - overflow)));
    }
}

void GlobalRouter::setCost(){
    for(auto &e : grid){
        e.cost = cost(e);
    }
}

void GlobalRouter::setStage(int s) { stage = s; }

void GlobalRouter::preroute(RoutingAlg alg){
    sortNets();
    for(auto &net: nets){
        net.isPlaced = false;
        switch(alg){
        case RoutingAlg::LShape:    routeLshape(net);   break;
        case RoutingAlg::ZShape:    routeZshape(net);   break;
        case RoutingAlg::Monotonic: routeMonotonic(net);break;
        case RoutingAlg::AStar:     routeAstar(net);    break;
        default:                    routeLshape(net);   break;
        }
        place(net);
        for(auto &rp : net.path){
            Edge &e = grid.getEdge(rp);
            e.cost = cost(e);
        }
    }
}

void GlobalRouter::route(RoutingAlg alg){
    // cout<<"Routing with alg "<<static_cast<int>(alg)<<endl;
    sortNets();
    for(auto &net: nets){
        if(net.overflow > 0){
            ripup(net);
            switch(alg){
            case RoutingAlg::LShape:    routeLshape(net);   break;
            case RoutingAlg::ZShape:    routeZshape(net);   break;
            case RoutingAlg::Monotonic: routeMonotonic(net);break;
            case RoutingAlg::AStar:     routeAstar(net);    break;
            default:                    routeLshape(net);   break;
            }
            place(net);
            for(auto &rp : net.path){
                Edge &e = grid.getEdge(rp);
                e.cost = cost(e);
            }
        }
    }
}

void GlobalRouter::postroute(bool assend){
    sortNets(assend);
    for(auto &net: nets){
        vector<RPoint>snap_path = net.path;
        int snap_wlen = snap_path.size();
        ripup(net);
        routeAstar(net, true);
        int new_wlen = net.path.size();
        if(snap_wlen < new_wlen){
            net.path = snap_path;
            net.wlen = snap_wlen;
        }else{
            net.wlen = new_wlen;
        }
        place(net);
        for(auto &rp : net.path){
            Edge &e = grid.getEdge(rp);
            e.cost = cost(e);
        }
    }
}

void GlobalRouter::place(Net& net){
    assert(net.isPlaced == false && "Net is already placed");
    for(auto &rp : net.path){
        Edge &e = grid.getEdge(rp);
        e.occupy(net);
    }
    net.isPlaced = true;
}

void GlobalRouter::ripup(Net& net){
    assert(net.isPlaced == true && "Net is not placed yet");
    for(auto &rp : net.path){
        Edge &e = grid.getEdge(rp);
        e.demand--;
        e.reroute++;
        e.cost = cost(e);
    }
    net.isPlaced = false;
    net.reroute++;
}

void GlobalRouter::routeLshape(Net& net){
    auto f=net.f;
    auto t=net.t;
    Point m1(f.x, t.y), m2(t.x, f.y);
    auto calcPathCost = [&](Point p1, Point p2) -> double {
        double tot_cost = 0.0;
        if(p1.x == p2.x){ // vertical
            int y1 = min(p1.y, p2.y);
            int y2 = max(p1.y, p2.y);
            for(int y=y1; y<y2; y++){
                tot_cost += grid.getEdge(p1.x, y, false).cost;
            }
        }else{ // horizontal
            int x1 = min(p1.x, p2.x);
            int x2 = max(p1.x, p2.x);
            for(int x=x1; x<x2; x++){
                tot_cost += grid.getEdge(x, p1.y, true).cost;
            }
        }
        return tot_cost;
    };
    double cost1 = calcPathCost(f, m1) + calcPathCost(m1, t);
    double cost2 = calcPathCost(f, m2) + calcPathCost(m2, t);
    auto m = (cost1 == cost2)? (std::uniform_int_distribution<int>(0,1)(rng) ? m1 : m2) : (cost1 < cost2 ? m1 : m2);
    auto buildpath = [&](Point p1, Point p2, vector<RPoint> &path){
        if(p1.x == p2.x){ // vertical
            int y1 = min(p1.y, p2.y);
            int y2 = max(p1.y, p2.y);
            for(int y=y1; y<y2; y++){
                path.emplace_back(RPoint(p1.x, y, false));
            }
        }else{ // horizontal
            int x1 = min(p1.x, p2.x);
            int x2 = max(p1.x, p2.x);
            for(int x=x1; x<x2; x++){
                path.emplace_back(RPoint(x, p1.y, true));
            }
        }
    };
    net.path.clear();
    net.path.reserve(abs(f.x - t.x) + abs(f.y - t.y));
    buildpath(f, m, net.path);
    buildpath(m, t, net.path);
}

void GlobalRouter::routeZshape(Net& net){
    int zw=abs(net.f.x - net.t.x)+1, zh=abs(net.f.y - net.t.y)+1;
    int offx = min(net.f.x, net.t.x), offy = min(net.f.y, net.t.y);
    struct ZNode{
        double cost;
        vector<Point> froms;
        ZNode() : cost(0.0) {}
    };
    struct Table{
        int offx, offy;
        vector<vector<ZNode>>cells;
        ZNode& get(int x, int y){
            if(PRINT_LOG) cout<<"Get Table Node: ("<<x<<","<<y<<") with offset ("<<offx<<","<<offy<<")"<<endl;
            return cells[x - offx][y - offy];
        }
        Table(int w, int h, int offx, int offy){
            if(PRINT_LOG) cout<<"Construct Table with size ("<<w<<","<<h<<") and offset ("<<offx<<","<<offy<<")"<<endl;
            this->offx = offx;
            this->offy = offy;
            cells.resize(w);
            for(int i=0; i<w; i++){
                cells[i].resize(h);
                for(int j=0; j<h; j++){
                    cells[i][j].cost = 0;
                }
            }
        } 
    }VHV(zw,zh, offx, offy), HVH(zw,zh, offx, offy);
    int dirx = (net.t.x - net.f.x)>=0 ? 1 : -1;
    int diry = (net.t.y - net.f.y)>=0 ? 1 : -1;
    // ---------- build VHV ----------
    VHV.get(net.f.x, net.f.y).cost = 0.0;
    for (int py = net.f.y, y = py + diry; py != net.t.y; py = y, y += diry) { //V
        auto& prev = VHV.get(net.f.x, py);
        auto& cur  = VHV.get(net.f.x, y);
        double c = prev.cost + grid.getEdge(net.f.x, std::min(py, y), false).cost;
        cur.cost = c;
        cur.froms.push_back(Point(net.f.x, py));
    }
    for (int y = net.f.y; y != net.t.y+diry; y += diry) { //H
        for (int px=net.f.x, x = px + dirx;px != net.t.x; px = x, x += dirx) {
            auto& prev = VHV.get(px, y);
            auto& cur  = VHV.get(x, y);
            double c = prev.cost + grid.getEdge(std::min(px, x), y, true).cost;
            if (cur.cost == 0 || c < cur.cost) {
                cur.cost = c;
                cur.froms.push_back(Point(px, y));
            }
        }
    }
    for (int py = net.f.y, y = py + diry; py != net.t.y; py = y, y += diry) { //V
        auto& prev = VHV.get(net.t.x, py);
        auto& cur  = VHV.get(net.t.x, y);
        double c = prev.cost + grid.getEdge(net.t.x, std::min(py, y), false).cost;
        if (cur.cost == 0 || c == cur.cost) {
            cur.cost = c;
            cur.froms.push_back(Point(net.t.x, py));
        }else if(c < cur.cost){
            cur.cost = c;
            cur.froms[0] = Point(net.t.x, py);
        }
    }
    // ---------- build HVH ----------
    HVH.get(net.f.x, net.f.y).cost = 0.0;
    for (int px = net.f.x, x = px + dirx; px != net.t.x; px = x, x += dirx) { //H
        auto& prev = HVH.get(px, net.f.y);
        auto& cur  = HVH.get(x, net.f.y);
        double c = prev.cost + grid.getEdge(std::min(px, x), net.f.y, true).cost;
        cur.cost = c;
        cur.froms.push_back(Point(px, net.f.y));
    }
    for (int x = net.f.x; x != net.t.x+dirx; x += dirx) { //V
        for (int py=net.f.y, y = py + diry;py != net.t.y; py = y, y += diry) {
            auto& prev = HVH.get(x, py);
            auto& cur  = HVH.get(x, y);
            double c = prev.cost + grid.getEdge(x, std::min(py, y), false).cost;
            if (cur.cost == 0 || c < cur.cost) {
                cur.cost = c;
                cur.froms.push_back(Point(x, py));
            }
        }
    }
    for (int px = net.f.x, x = px + dirx; px != net.t.x; px = x, x += dirx) { //H
        auto& prev = HVH.get(px, net.t.y);
        auto& cur  = HVH.get(x, net.t.y);
        double c = prev.cost + grid.getEdge(std::min(px, x), net.t.y, true).cost;
        if (cur.cost == 0 || c == cur.cost) {
            cur.cost = c;
            cur.froms.push_back(Point(px, net.t.y));
        }else if(c < cur.cost){
            cur.cost = c;
            cur.froms[0] = Point(px, net.t.y);
        }
    }
    uniform_int_distribution<int>fifty_percent(0,1);
    auto& good_table = (VHV.get(net.t.x, net.t.y).cost == HVH.get(net.t.x, net.t.y).cost) ?
        (fifty_percent(rng) ? VHV : HVH) :
        (VHV.get(net.t.x, net.t.y).cost < HVH.get(net.t.x, net.t.y).cost ? VHV : HVH);
    // ---------- backtrack ----------
    net.path.clear();
    int curx=net.t.x, cury=net.t.y;
    while(!(curx==net.f.x && cury==net.f.y)){
        auto& node = good_table.get(curx, cury);
        assert(node.froms.size() > 0 && "No froms in backtrack");
        Point from = node.froms.size()>=2?node.froms[fifty_percent(rng)]:node.froms[0];
        net.path.emplace_back(RPoint(from.x, from.y, curx, cury));
        curx = from.x;
        cury = from.y;
    }
}

void GlobalRouter::routeMonotonic(Net& net){
    // cout<<"Route Monotonic for Net "<<net.name<<endl;
    expandBox(net);
    HUMRouter hum(grid, net.f, net.t, net.bbox, rng);
    hum.route();
    hum.buildPath(net.path);
}

void GlobalRouter::routeAstar(Net& net, bool isPost){
    // cout<<"Route A* for Net "<<net.name<<endl;
    expandBox(net);
    MazeRouter mazeft(grid, net.f, net.t, net.bbox);
    MazeRouter mazetf(grid, net.t, net.f, net.bbox);
    double cost_ft=0.0, cost_tf=0.0;
    #pragma omp parallel sections num_threads(2)
    {
        #pragma omp section
        {
            mazeft.route(isPost);
            cost_ft = mazeft.getGoalCost();
        }

        #pragma omp section
        {
            mazetf.route(isPost);
            cost_tf = mazetf.getGoalCost();
        }
    }
    if(cost_ft == cost_tf){
        if(std::uniform_int_distribution<int>(0,1)(rng)){
            mazeft.buildPath(net.path);
        }else{
            mazetf.buildPath(net.path);
        }
    }else if(cost_ft < cost_tf){
        mazeft.buildPath(net.path);
    }else{
        mazetf.buildPath(net.path);
    }
}

void GlobalRouter::expandBox(Net &net){
    if(net.bbox.width() >= W && net.bbox.height() >= H) return;
    int r=net.reroute, delta;
    if(r<=Config::BOX_EXPAND::threshold[0]) delta = Config::BOX_EXPAND::sz[0];
    else if(r<=Config::BOX_EXPAND::threshold[1]) delta = Config::BOX_EXPAND::sz[1];
    else delta = Config::BOX_EXPAND::sz[2];

    int vert_cnt=0, hori_cnt=0;
    for(auto &rp : net.path){
        auto &e = grid.getEdge(rp);
        if(e.isOverflow()){
            if(rp.hori) hori_cnt++;
            else vert_cnt++;
        }
    }
    bool expand_x = (vert_cnt == hori_cnt) ? 
                        (std::uniform_int_distribution<int>(0,1)(rng) ? true : false) : 
                        (vert_cnt > hori_cnt ? true : false);
    if(net.bbox.width() >= W) expand_x = false;
    if(net.bbox.height() >= H) expand_x = true;
    if(expand_x){
        net.bbox.lx = max(0, net.bbox.lx - delta);
        net.bbox.hx = min(W-1, net.bbox.hx + delta);
    }else{
        net.bbox.ly = max(0, net.bbox.ly - delta);
        net.bbox.hy = min(H-1, net.bbox.hy + delta);
    }
}

bool GlobalRouter::check_of(){
    int maxof=0, totof=0;
    for(auto &e : grid){
        e.history += e.overflow_cnt;
        e.of_history += (e.isOverflow() ? 1 : 0);
        e.overflow_cnt = 0;
        if(e.isOverflow()){
            auto of = e.demand - e.cap;
            totof += of;
            if(of > maxof) maxof = of;
        }
    }
    int net_of_cnt = 0, totwl=0;
    for(auto &net : nets){
        net.wlen = net.path.size();
        net.overflow = 0;
        net.of_edge_cost = 0.0;
        for(auto &rp : net.path){
            Edge &e = grid.getEdge(rp);
            if(e.isOverflow()){
                net.overflow++;
                net.of_edge_cost += e.cost;
            }
        }
        if(net.overflow > 0) net_of_cnt++;
        totwl += net.wlen;
    }
    if(PRINT_LOG){
        cout << "Max overflow: " << maxof << ", Total overflow: " << totof << ", Overflowed nets: " << net_of_cnt << "\n";
    }
    total_overflow = totof;
    total_wlen = totwl;
    max_overflow = maxof;
    return totof > 0;
}

int GlobalRouter::check_wlen(){
    int totwl=0;
    for(auto &net : nets){
        net.wlen = net.path.size();
        totwl += net.wlen;
    }
    total_wlen = totwl;
    return totwl;
}