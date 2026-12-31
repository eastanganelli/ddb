#!/usr/bin/env bash
# Arma los archivos de un release. Uso: package.sh <ddb|ddbd> <release|debug> <version> <entrada> <salida>
# En <entrada> hay una carpeta <binario>-<destino> por cada destino.
set -euo pipefail
bin=$1 kind=$2 version=$3
IN=$(cd "$4" && pwd); mkdir -p "$5"; OUT=$(cd "$5" && pwd)
ROOT=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
prefix=$bin-$version; [[ $kind == release ]] || prefix+=-$kind
for target in windows-x64 linux-x64 linux-arm64 macos-arm64 macos-x64; do
  name=$prefix-$target; ext=; [[ $target != windows-* ]] || ext=.exe
  mkdir "$T/$name"
  install -m 755 "$IN/$bin-$target/$bin$ext" "$T/$name/"
  # mbedTLS va enlazado en el binario: su licencia tiene que acompanarlo.
  cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY.md" "$T/$name/"
  cp "$ROOT/third_party/mbedtls/LICENSE" "$T/$name/LICENSE-mbedtls"
  if [[ $ext ]]; then (cd "$T" && zip -qr "$OUT/$name.zip" "$name")
  else tar -C "$T" --owner=0 --group=0 -czf "$OUT/$name.tar.gz" "$name"; fi
done
cd "$OUT" && sha256sum "$prefix"-* >SHA256SUMS
