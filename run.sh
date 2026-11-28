#!/bin/bash
set -e

cd "$(dirname "$0")"

g++ -std=c++17 -O2 -Wall -Wextra \
    src/main.cpp src/sim.cpp src/render.cpp \
    -o build/particle_life \
    -I/usr/local/include \
    -L/usr/local/lib \
    -lraylib -lGL -lm -lpthread -ldl -lrt \
    -lX11 -lXrandr -lXinerama -lXi -lXcursor

./build/particle_life
