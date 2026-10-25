#pragma once
#include "data.hpp"
#include "config.hpp"
#include <vector>
#include <cassert>
#include <iostream>

struct Edge{
    int cap, demand;
    int used;
    int history;
    int overflow_cnt;
    int of_history; //everytime overflow, +1
    int reroute;
    double cost;
    Edge() : cap(0), demand(0), used(0), history(0), overflow_cnt(0), of_history(0), reroute(0), cost(1.0) {}
    Edge(int c) : cap(c), demand(0), used(0), history(0), overflow_cnt(0), of_history(0), reroute(0), cost(1.0) {}
    void occupy(Net& net){
        if(net.overflow) overflow_cnt++;
        demand++;
    }
    bool isOverflow() const {
        return demand > cap;
    }
};


class GridGraph {
private:
    int w, h;
    int vsize, hsize; //vertical edge size, horizontal edge size
    std::vector<Edge>edges; // 0~vsize-1: vertical edges, vsize~vsize+hsize-1: horizontal edges
    Edge& getEdgeImpl(int x, int y, bool hori) {
        if (PRINT_LOG)
            std::cout << "getEdge: (" << x << "," << y << "), hori: " << hori << "\n";

        if (hori) {
            assert(x >= 0 && x <= w-1 && y >= 0 && y < h);
            return edges[vsize + x + y*(w-1)];
        } else {
            assert(x >= 0 && x < w && y >= 0 && y < h-1);
            return edges[x + y*w];
        }
    }
public:
    /*
        y ↑
        | (0,2)  (1,2)  (2,2) ...
        | (0,1)  (1,1)  (2,1) ...
        | (0,0)  (1,0)  (2,0) ...
        +----------------------→ x
    */
    GridGraph() : w(0), h(0), vsize(0), hsize(0) { }
    void init(int width, int height, int v_cap, int h_cap) {
        w = width;
        h = height;
        vsize = w * (h - 1);
        hsize = (w - 1) * h;
        edges.clear();
        edges.resize(vsize + hsize);
        for(int y=0; y<h-1; y++){
            for(int x=0; x<w; x++){
                edges[x + y * w] = Edge(v_cap); // vertical edge
            }
        }
        for(int y=0; y<h; y++){
            for(int x=0; x<w-1; x++){
                edges[vsize + x + y * (w-1)] = Edge(h_cap); // horizontal edge
            }
        }
    }
    Edge& getEdge(int x, int y, bool hori){
        return getEdgeImpl(x, y, hori);
    }
    Edge& getEdge(const RPoint &rp) {
        return getEdge(rp.x, rp.y, rp.hori);
    }
    const Edge& getEdge(int x, int y, bool hori) const{
        return const_cast<GridGraph*>(this)->getEdgeImpl(x, y, hori);
    }
    const Edge& getEdge(const RPoint &rp) const {
        return getEdge(rp.x, rp.y, rp.hori);
    }
    auto begin() { return edges.begin(); }
    auto end() { return edges.end(); }
    auto begin() const { return edges.begin(); }
    auto end() const { return edges.end(); }
};