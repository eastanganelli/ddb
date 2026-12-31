#!/usr/bin/env bash
# Arma los archivos de un release. Uso: package.sh <carpeta con <bin>-<destino>/> <salida>
set -euo pipefail
IN=$(cd "$1" && pwd); mkdir -p "$2"; OUT=$(cd "$2" && pwd)
ROOT=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
for bin in ddb ddbd; do
  for target in windows-x64 linux-x64 linux-arm64 macos-arm64 macos-x64; do
    name=$bin-$target; ext=; [[ $target != windows-* ]] || ext=.exe
    mkdir "$T/$name"
    install -m 755 "$IN/$name/$bin$ext" "$T/$name/"
    # mbedTLS va enlazado en el binario: su licencia tiene que acompanarlo.
    cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY.md" "$T/$name/"
    cp "$ROOT/third_party/mbedtls/LICENSE" "$T/$name/LICENSE-mbedtls"
    if [[ $ext ]]; then (cd "$T" && zip -qr "$OUT/$name.zip" "$name")
    else tar -C "$T" --owner=0 --group=0 -czf "$OUT/$name.tar.gz" "$name"; fi
  done
done
cd "$OUT" && sha256sum ddb-* ddbd-* >SHA256SUMS
