#!/bin/bash
# Always run with 6 cores; the OpenMP thread count is set inside main_omp.cpp.
# Set "a" to the thread count compiled into ./hw4 before each batch; it only
# Make sure compile before running this script.
# names the log files: log/case<CASE>_${a}core_<T>.log

a=6

mkdir -p log

for t in 1 2 3 4 5; do
    run -c 6 -- ./hw4 ../testcase/public1.txt ./public1.out > ./log/case1_${a}core_${t}.log
    run -c 6 -- ./hw4 ../testcase/public2.txt ./public2.out > ./log/case2_${a}core_${t}.log
    run -c 6 -- ./hw4 ../testcase/public3.txt ./public3.out > ./log/case3_${a}core_${t}.log
    run -c 6 -- ./hw4 ../testcase/public4.txt ./public4.out > ./log/case4_${a}core_${t}.log
    run -c 6 -- ./hw4 ../testcase/ispd08_newblue5.txt ./5.out > ./log/case5_${a}core_${t}.log
    run -c 6 -- ./hw4 ../testcase/ispd08_newblue5_z16.txt ./5_16.out > ./log/case5_16_${a}core_${t}.log
    run -c 6 -- ./hw4 ../testcase/ispd08_newblue7.txt ./7.out > ./log/case7_${a}core_${t}.log
    run -c 6 -- ./hw4 ../testcase/ispd08_newblue7_z16.txt ./7_16.out > ./log/case7_16_${a}core_${t}.log
done
