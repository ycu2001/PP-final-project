#include "data.hpp"
#include "gridGraph.hpp"
#include "globalRouter.hpp"
#include "config.hpp"

#include <iostream>
#include <random>
#include <fstream>
#include <cassert>
#include <chrono>

using namespace std;

int main(int argc, char** argv){
    if(argc != 3) {
        cerr << "Usage: " << argv[0] << "  <input file> <output file>" << endl;
        return 1;
    }
    mt19937 rng(Config::SEED);
    Data data;
    auto start = chrono::steady_clock::now();
    ifstream fp(argv[1]);
    assert(fp.is_open() && "Failed to open input file");
    data.parseInput(fp);
    fp.close();
    BestResult best_result(data.net_cnt);
    // cout << "Start routing..." << endl;

    GlobalRouter gr(data, rng);
    gr.setTime(start, 430.0); // seconds
    gr.run();
    best_result.checkNewResult(gr.getTotalWlen(), gr.getTotalOverflow(), gr.getNets());

    ofstream ofs(argv[2]);
    assert(ofs.is_open() && "Failed to open output file");
    ofs << best_result;
    ofs.close();
}