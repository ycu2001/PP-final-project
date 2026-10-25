#pragma once

namespace Config {
    constexpr int SEED = 48763;
    constexpr double ep = 1e-9; //epsilon
    namespace SORT {
        constexpr int w_overflow = 60;
        constexpr int w_ofcost = 3;
    }
    namespace COST {
        constexpr int TableSz[] = {1024, 64, 131};
        constexpr int Off1 = TableSz[0] / 4;
        constexpr double H1 = 1.0;
        constexpr double H2 = 200;
        constexpr double K = 0.3;
        constexpr double K2 = 3.6;
        constexpr double Z = 100.0;
        constexpr double base_cost2 = 100.0;
        constexpr double W3 = 0.05;
        constexpr double Astar_H1 = 0.1;
        constexpr double K3 = 3.5;
        constexpr double MAZE_H_WEIGHT[] = {0.0, 1.0, 1.0, 10.0, 0.7, 1.0, 1.0, 10.0, 1.0};
        constexpr double RATIO_WT = 0.5;
        constexpr double ratio_alpha = 0.5;
        constexpr double ratio_beta = 5.0;
        constexpr double SIG_K = 1.0;
        constexpr double W_SIGMOID = 5.0;
        constexpr double EXP_K = 0.00125;
        constexpr double W_EXP = 1.0;
        constexpr int overflow_threshold = 10;
    }
    namespace BOX_EXPAND {
        constexpr int threshold[] = {2,5};
        constexpr int sz[] = {2,4,8};
    }
    constexpr int OFSTAGETHRESHOLD = 1;
    constexpr int MonotonicSigThres = 12;
    constexpr int AStarSigThres = 7;
}

#define PRINT_LOG 0