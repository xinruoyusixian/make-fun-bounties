#!/bin/sh
set -e
cd "$(dirname "$0")"
g++ -O3 -march=native -pthread -std=c++17 -o solver solver.cpp
echo BUILD_OK
