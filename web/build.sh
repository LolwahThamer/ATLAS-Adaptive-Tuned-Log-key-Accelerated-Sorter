#!/bin/sh
# Compiles the C++ code to docs/atlas.wasm.  Needs Zig:  pip install ziglang
set -e
cd "$(dirname "$0")/.."
python3 -m ziglang c++ -target wasm32-wasi -mexec-model=reactor -std=c++17 -O2 \
    -fno-exceptions -s -o docs/atlas.wasm web/atlas_wasm.cpp src/atlas.cpp
