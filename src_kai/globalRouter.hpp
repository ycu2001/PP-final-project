#pragma once
#include "gridGraph.hpp"
#include "data.hpp"
#include "config.hpp"
#include "HUMRouter.hpp"
#include "MazeRouter.hpp"

#include <vector>
#include <random>
#include <chrono>

class GlobalRouter {
private:
    int W, H;
    int V_CAP, H_CAP;
    int num_nets;
    std::vector<Net> nets;
    GridGraph grid;
    std::vector<double> ctable1, ctable2, ctable3; //cost tables for 3 stages
    std::vector<double> sigtable; //table for sigmoid
    double calc_cost1(int overflow);
    int stage = 1; //current stage for cost calculation
    double weight_h = 0.05;
    bool first_route = true;
    int total_overflow;
    int total_wlen;
    int max_overflow;

    std::mt19937& rng;
    std::chrono::steady_clock::time_point start_time;
    double time_limit = 450.0; // seconds
public:
    enum class RoutingAlg {
        LShape,
        ZShape,
        Monotonic,
        AStar
    };
    GlobalRouter(Data &data, std::mt19937 &rng);
    void setTime(std::chrono::steady_clock::time_point start, double limit); //seconds
    std::vector<Net>& getNets() { return nets; }
    bool timeOut();
    void run();
    int getTotalOverflow() const { return total_overflow; }
    int getTotalWlen() const { return total_wlen; }

    //step functions, can be called in run or called externally for testing
    void sortNets(bool assend=true);
    void buildTable();
    void buildSigTable(int allow_of = 0);
    void setStage(int s);
    void setCost();
    void preroute(RoutingAlg alg);
    void route(RoutingAlg alg);
    void postroute(bool assend=true);

    double cost(Edge &e);
    void place(Net& net);
    void ripup(Net& net);
    void routeLshape(Net& net);
    void routeZshape(Net& net);
    void routeMonotonic(Net& net);
    void routeAstar(Net& net, bool isPost=false);

    void expandBox(Net &net);
    bool check_of();
    int check_wlen();
};
