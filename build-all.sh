#!/usr/bin/env bash
# Compila ddb y ddbd para los tres sistemas en dist/. Requiere cmake, ninja y zig (o usa container/Dockerfile).
# Uno solo: BINS=ddbd ./build-all.sh windows-x64. Con simbolos y sin optimizar: BUILD_TYPE=Debug
set -euo pipefail
cd "$(dirname "$0")"
OUT=${OUT:-dist}; WORK=${WORK:-build}; read -ra BINS <<<"${BINS:-ddb ddbd}"
BUILD_TYPE=${BUILD_TYPE:-Release}; strip=-s; [[ $BUILD_TYPE == Release ]] || strip=
declare -A TARGETS=(
  [windows-x64]=x86_64-windows-gnu
  [linux-x64]=x86_64-linux-musl
  [linux-arm64]=aarch64-linux-musl
  [macos-arm64]=aarch64-macos.13.0
  [macos-x64]=x86_64-macos.13.0
)
for name in ${*:-"${!TARGETS[@]}"}; do
  cmake -S . -B "$WORK/$name" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DCMAKE_EXE_LINKER_FLAGS="$strip" \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/zig.cmake" -DZIG_TARGET="${TARGETS[$name]}" >/dev/null
  cmake --build "$WORK/$name" --target "${BINS[@]}"
  mkdir -p "$OUT/$name"
  ext=; [[ $name == windows-* ]] && ext=.exe
  for bin in "${BINS[@]}"; do cp "$WORK/$name/$bin$ext" "$OUT/$name/"; done
done
