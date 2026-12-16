#!/bin/sh
# PC test programs of the maze renderer: build/port/gpu_test.exe (GPU code translated to C vs a reference RAM image)
set -e
cd "$(dirname "$0")"
gcc -O2 -std=gnu99 -w -o ../../build/port/gpu_test.exe gpu_test.c ../src/jag_gpu.c ../src/gpu_code.c ../src/jag_gpuint.c ../src/maze_fast.c ../src/maze_walls.c
echo built ../../build/port/gpu_test.exe
