#!/bin/sh
# Builds Clarus for Linux: a .deb and an AppImage in app/src-tauri/target/release/bundle.
#   sh build-linux.sh           everything
#   sh build-linux.sh engine    only the engine and its libraries (into app/engine-bin)
#   sh build-linux.sh app       only the app, with the engine built before
# What to install first: docs/DEVELOPMENT.md, "Build on Linux".
set -e
cd "$(dirname "$0")"
root=$(pwd)
what=${1:-all}
jobs=${JOBS:-$(nproc)}

if [ "$what" != app ]; then
  # High quality noise removal
  (cd engine/thirdparty/deepfilternet/clarus_df && cargo build --release)
  cp engine/thirdparty/deepfilternet/clarus_df/target/release/libclarus_df.so engine/thirdparty/deepfilternet/bin/
  # AI voices
  sh engine/thirdparty/rvc-native/build-so.sh
  # The engine and the voice command helper, then the helper for CPUs without AVX2
  cmake -S engine -B engine/build -DCMAKE_BUILD_TYPE=Release
  cmake --build engine/build -j "$jobs" --target clarus_engine clarus_ai
  cmake -S engine -B engine/build-ai-compat -DCMAKE_BUILD_TYPE=Release -DCLARUS_AI_LEVEL=compat
  cmake --build engine/build-ai-compat -j "$jobs" --target clarus_ai
  (cd app && node scripts/copy-engine.js)
fi

if [ "$what" != engine ]; then
  cd "$root/app"
  [ -d node_modules/@tauri-apps ] || npm ci
  # APPIMAGE_EXTRACT_AND_RUN: the packaging tools then need no FUSE
  APPIMAGE_EXTRACT_AND_RUN=1 NO_STRIP=true npx tauri build
  ls -l src-tauri/target/release/bundle/deb/*.deb src-tauri/target/release/bundle/appimage/*.AppImage
fi
