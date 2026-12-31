# Rust. Windows y Linux x64: cargo directo. macOS y Linux arm64: cargo-zigbuild. shellcheck shell=bash
source "$RECIPES/native-common.sh"
recipe_build() {
  local triple cmd=build args=() bins bin
  case $TARGET in
    windows-x64) triple=x86_64-pc-windows-gnu ;;
    linux-x64) triple=x86_64-unknown-linux-gnu ;;
    linux-arm64) triple=aarch64-unknown-linux-gnu cmd=zigbuild ;;
    macos-arm64) triple=aarch64-apple-darwin cmd=zigbuild ;;
    macos-x64) triple=x86_64-apple-darwin cmd=zigbuild ;;
  esac
  [[ $MODE == debug ]] || args+=(--release)
  [[ -z $PROJECT ]] || args+=(--bin "$PROJECT")
  need cargo; [[ $cmd == build ]] || need cargo-zigbuild zig
  mapfile -t bins < <(cd "$SRC" && CARGO_TARGET_DIR="$WORK/cargo" cargo $cmd --target $triple "${args[@]}" \
    --message-format=json-render-diagnostics | jq -r 'select(.reason=="compiler-artifact" and .executable!=null) | .executable')
  ((${#bins[@]})) || die "cargo no genero ejecutables"
  for bin in "${bins[@]}"; do cp "$bin" "$OUT/"; done
  pick_exe
}
recipe_debug() { native_debug; }
recipe_logs() { ENVS=(RUST_BACKTRACE=1 RUST_LOG=debug); }
