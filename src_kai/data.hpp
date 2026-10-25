#pragma once

#include <string>
#include <vector>
#include <algorithm>
#include <cstdlib>
#include <istream>
#include <climits>
#include <random>
#include <cassert>

struct Point{
public:
    int x, y;
    Point(void) : x(0), y(0) {}
    Point(int x, int y) : x(x), y(y) {}
    Point(const Point &p) : x(p.x), y(p.y) {}
    ~Point() {}
};

struct RPoint{
public:
    int x, y;
    bool hori;
    RPoint(): x(0), y(0), hori(false) {}
    RPoint(int x, int y, bool h) : x(x), y(y), hori(h) {}
    RPoint(const RPoint &p) : x(p.x), y(p.y), hori(p.hori) {}
    RPoint(int x1, int y1, int x2, int y2){
        assert((x1 == x2) != (y1 == y2) && "RPoint must be horizontal or vertical");
        hori = (y1 == y2);
        if(hori){
            x = std::min(x1, x2);
            y = y1;
        }else{
            x = x1;
            y = std::min(y1, y2);
        }
    }
    RPoint(Point p1, Point p2){
        assert((p1.x == p2.x) != (p1.y == p2.y) && "RPoint must be horizontal or vertical");
        hori = (p1.y == p2.y);
        if(hori){
            x = std::min(p1.x, p2.x);
            y = p1.y;
        }else{
            x = p1.x;
            y = std::min(p1.y, p2.y);
        }
    }
};

struct Box{
public:
    int lx, ly, hx, hy;
    Box() : lx(0), ly(0), hx(0), hy(0) {}
    Box(Point p1, Point p2) {
        lx = std::min(p1.x, p2.x);
        ly = std::min(p1.y, p2.y);
        hx = std::max(p1.x, p2.x);
        hy = std::max(p1.y, p2.y);
    }
    int width() const { return hx - lx + 1; }
    int height() const { return hy - ly + 1; }
};

class Net{
public:
    std::string name;
    Point f, t; // from, to
    int wlen;
    bool isPlaced;
    int overflow;
    int reroute;
    double of_edge_cost;
    uint32_t rand_ord; //for random ordering
    std::vector<RPoint> path;
    Box bbox;
    Net(std::string _n, int fx, int fy, int tx, int ty)
        : name(_n), f(Point(fx, fy)), t(Point(tx, ty)), wlen(0),
          isPlaced(false), overflow(false), reroute(0), of_edge_cost(0), bbox(f, t) {}
    int HPWL() const {
        return abs(f.x - t.x) + abs(f.y - t.y);
    }
    int BoxArea() const {
        return (bbox.hx - bbox.lx + 1) * (bbox.hy - bbox.ly + 1);
    }
    void setOrd(std::mt19937 &rng){
        rand_ord = rng();
    }
};

class NetResult{
public:
    std::string name;
    int wlen;
    std::vector<RPoint> path;
    NetResult(Net &net) : name(net.name), wlen(net.wlen), path(net.path) {}
    friend std::ostream& operator<<(std::ostream &os, const NetResult &nr){
        os << "Net " << nr.name << "\n";
        for(const auto &rp : nr.path){
            os << "Segment " << rp.x << " " << rp.y << " " << rp.x+(rp.hori?1:0) << " " << rp.y+(rp.hori?0:1) << "\n";
        }
        return os;
    }
};

class Data{
public:
    int W, H;
    int V_CAP, H_CAP; //but input order is H_CAP, V_CAP
    int net_cnt;
    std::vector<Net> nets;
    void parseInput(std::istream &is){
        std::string keyword;
        is >> keyword >> W >> H; // Grid W H
        is.ignore(INT_MAX, '\n');
        is >> keyword >> H_CAP >> V_CAP; // Capacity H_CAP V_CAP
        is.ignore(INT_MAX, '\n');
        is >> keyword >> net_cnt; // NumNets N
        is.ignore(INT_MAX, '\n');
        nets.clear();
        nets.reserve(net_cnt);
        for(int i=0; i<net_cnt; i++){
            std::string net_name;
            int pin_cnt;
            is >> keyword >> net_name >> pin_cnt; // Net N1 2
            is.ignore(INT_MAX, '\n');
            int fx, fy, tx, ty;
            std::string pin_name;
            is >> keyword >> pin_name >> fx >> fy; // Pin P1 x y
            is.ignore(INT_MAX, '\n');
            is >> keyword >> pin_name >> tx >> ty; // Pin P2 x y
            is.ignore(INT_MAX, '\n');
            nets.push_back(Net(net_name, fx, fy, tx, ty));
        }
    }
    void setNetOrd(std::mt19937 &rng){
        for(auto &net : nets){
            net.setOrd(rng);
        }
    }
};

struct BestResult{
public:
    int total_wlen;
    int overflow_cnt;
    std::vector<NetResult> net_results;
    BestResult(int netssize) : total_wlen(INT_MAX), overflow_cnt(INT_MAX), net_results() {
        net_results.reserve(netssize);
    }
    bool checkNewResult(int new_wlen, int new_overflow_cnt, std::vector<Net>& nets){
        if(new_overflow_cnt > overflow_cnt){
            return false;
        }else if(new_overflow_cnt == overflow_cnt && new_wlen >= total_wlen){
            return false;
        }
        // update best result
        total_wlen = new_wlen;
        overflow_cnt = new_overflow_cnt;
        net_results.clear();
        for(auto &net : nets){
            net_results.push_back(NetResult(net));
        }
        return true;
    }
    friend std::ostream& operator<<(std::ostream &os, const BestResult &br){
        os << "Wirelength " << br.total_wlen << "\n";
        for(const auto &nr : br.net_results){
            os << nr;
        }
        return os;
    }
};