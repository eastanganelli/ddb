# C/C++ con CMake. Windows: MinGW-w64. Linux x64: GCC. macOS y Linux arm64: Zig. shellcheck shell=bash
source "$RECIPES/native-common.sh"
recipe_build() {
  [[ -f $SRC/CMakeLists.txt ]] || die "falta CMakeLists.txt"
  need cmake ninja
  case $TARGET in windows-x64) need x86_64-w64-mingw32-g++-posix ;; linux-x64) need g++ ;; *) need zig ;; esac
  local type=Release flags=() b
  [[ $MODE == debug ]] && type=Debug
  b=$WORK/build/$TARGET-$type
  case $TARGET in
    windows-x64) flags=(-DCMAKE_TOOLCHAIN_FILE="$DDB_SHARE/cmake/mingw.cmake") ;;
    linux-x64) flags=("-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc" "-DCMAKE_BUILD_RPATH=\$ORIGIN") ;;
    linux-arm64) flags=(-DCMAKE_TOOLCHAIN_FILE="$DDB_SHARE/cmake/zig.cmake" -DZIG_TARGET=aarch64-linux-gnu.2.28) ;;
    macos-arm64) flags=(-DCMAKE_TOOLCHAIN_FILE="$DDB_SHARE/cmake/zig.cmake" -DZIG_TARGET=aarch64-macos.13.0) ;;
    macos-x64) flags=(-DCMAKE_TOOLCHAIN_FILE="$DDB_SHARE/cmake/zig.cmake" -DZIG_TARGET=x86_64-macos.13.0) ;;
  esac
  if [[ $MODE == debug ]]; then  # logs al instante, sin tocar el codigo del proyecto
    local cc=(gcc)
    case $TARGET in
      windows-x64) cc=(x86_64-w64-mingw32-gcc-posix) ;;
      linux-arm64) cc=(zig cc -target aarch64-linux-gnu.2.28) ;;
      macos-arm64) cc=(zig cc -target aarch64-macos.13.0) ;;
      macos-x64) cc=(zig cc -target x86_64-macos.13.0) ;;
    esac
    mkdir -p "$b"
    "${cc[@]}" -O1 -c "$DDB_SHARE/ddb_live_output.c" -o "$b/ddb_live_output.o"
    flags+=(-DCMAKE_EXE_LINKER_FLAGS_DEBUG="$b/ddb_live_output.o")
  fi
  cmake -S "$SRC" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=$type "${flags[@]}" \
    -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$b/ddb-bin" -DCMAKE_LIBRARY_OUTPUT_DIRECTORY="$b/ddb-bin" >"$WORK/cmake.log" ||
    { cat "$WORK/cmake.log"; die "fallo la configuracion de CMake"; }
  cmake --build "$b"
  [[ -d $b/ddb-bin ]] || die "la compilacion no genero ejecutables"
  cp -r "$b/ddb-bin/." "$OUT/"
  pick_exe
}
recipe_debug() { native_debug; }
recipe_image() {
  APT=(git cmake ninja-build)   # git, para FetchContent
  case $TARGET in windows-x64) APT+=(g++-mingw-w64-x86-64-posix) ;; linux-x64) APT+=(g++) ;; *) image_zig ;; esac
  image_gdb
}
