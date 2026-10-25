#pragma once

#include "gridGraph.hpp"
#include "data.hpp"

#include <vector>
#include <limits>
#include <cassert>
#include <random>

#define humdebug 1

class HUMRouter {
private:
    const GridGraph& grid;
    Point f,t;
    int w, h;
    int lx, ly, hx, hy;
    std::mt19937& rng;
    struct DPTable {
        int w, h;
        int offx, offy;
        std::vector<double> costs;
        std::vector<std::vector<Point>> froms;
        DPTable() : w(0), h(0), offx(0), offy(0) {}
        DPTable(const Box& box)
            : w(box.width()), h(box.height()), offx(box.lx), offy(box.ly),
              costs(w * h, std::numeric_limits<double>::infinity()),
              froms(w * h) {}
        inline int idx(int x, int y) const {
            // if(humdebug) std::cout << "idx called with x=" << x << ", y=" << y << std::endl;
            assert(x >= offx && x < offx + w && "x index out of range");
            assert(y >= offy && y < offy + h && "y index out of range");
            return (x - offx) + (y - offy) * w;
        }
        inline double& cost(int x, int y) {
            // if(humdebug) std::cout << "cost x=" << x << ", y=" << y << std::endl;
            return costs[idx(x,y)];
        }

        inline const double& cost(int x, int y) const {
            // if(humdebug) std::cout << "cost x=" << x << ", y=" << y << std::endl;
            return costs[idx(x,y)];
        }
        inline std::vector<Point>& from(int x, int y) {
            // if(humdebug) std::cout << "from x=" << x << ", y=" << y << std::endl;
            return froms[idx(x,y)];
        }

        inline const std::vector<Point>& from(int x, int y) const {
            // if(humdebug) std::cout << "from x=" << x << ", y=" << y << std::endl;
            return froms[idx(x,y)];
        }
    } costVF, costHF, costVT, costHT; // VH: unilateral direction, FT: start point is f or t
    void scanHori(int fx, int tx, int y, DPTable& table);
    void scanVert(int fy, int ty, int x, DPTable& table);
    void DPHori(Point from, Point to, DPTable& table);
    void DPVert(Point from, Point to, DPTable& table);
    void traceback(std::vector<RPoint>& path, Point m, DPTable& table); //trace path to m on specified table
    inline double calcCost(int x, int y) const{ 
        return std::min(costVF.cost(x,y), costHF.cost(x,y)) + std::min(costVT.cost(x,y), costHT.cost(x,y)); }
public:
    HUMRouter(const GridGraph& g, const Point& _f, const Point& _t, const Box& box, std::mt19937& _rng);
    void route();
    void buildPath(std::vector<RPoint>& path);
};