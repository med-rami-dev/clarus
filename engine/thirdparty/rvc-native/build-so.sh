#!/bin/sh
# Builds bin/libclarus_rvc.so (the RVC AI voices engine for Linux) with GCC 11 or newer.
# It runs on the CPU (AVX2); the graphics card backend is Windows only (DirectML).
# See build-dll.sh for the Windows one.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-g++}
FLAGS="-std=c++20 -O3 -DNDEBUG -mavx2 -mfma -mf16c -ffp-contract=off -fPIC -DRVCN_BUILD_SHARED -Iinclude -Isrc"
mkdir -p obj-linux bin
$CXX $FLAGS -c src/rvcn_c.cpp -o obj-linux/rvcn_c.o & c=$!
$CXX $FLAGS -c src/rvcn_stream.cpp -o obj-linux/rvcn_stream.o & s=$!
wait $c
wait $s
$CXX -shared -o bin/libclarus_rvc.so obj-linux/rvcn_c.o obj-linux/rvcn_stream.o -static-libgcc -static-libstdc++ -lpthread -ldl
echo "built bin/libclarus_rvc.so"
