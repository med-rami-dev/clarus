#!/bin/sh
# Builds bin/clarus_rvc.dll (the RVC AI voices engine for Windows) with MinGW-w64.
# Run on Linux (or WSL) with the x86_64-w64-mingw32 g++ "posix" compiler installed:
#   sudo apt install g++-mingw-w64-x86-64-posix
#   sh build-dll.sh
# The engine is written for clang/GCC, not MSVC, which is why it is a separate DLL
# that clarus_engine.exe loads at run time (like clarus_df.dll).
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++-posix}
FLAGS="-std=c++20 -O3 -DNDEBUG -mavx2 -mfma -mf16c -ffp-contract=off -DRVCN_WITH_DIRECTML -DRVCN_BUILD_SHARED \
  -Iinclude -Isrc -Ithird_party/DirectX-Headers/include"
mkdir -p obj bin
$CXX $FLAGS -c src/rvcn_c.cpp -o obj/rvcn_c.o &
$CXX $FLAGS -c src/rvcn_stream.cpp -o obj/rvcn_stream.o &
$CXX $FLAGS -c src/rvcn_directml_backend.cpp -o obj/rvcn_dml.o &
wait
$CXX -shared -o bin/clarus_rvc.dll obj/rvcn_c.o obj/rvcn_stream.o obj/rvcn_dml.o \
  -static -static-libgcc -static-libstdc++ -ld3d12 -ldxgi -ldxguid -lwinmm
echo "built bin/clarus_rvc.dll"
