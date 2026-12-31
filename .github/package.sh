#!/usr/bin/env bash
# Arma los archivos de un release. Uso: package.sh <ddb|ddbd|ddb-dev> <release|debug> <version> <entrada> <salida>
# En <entrada> hay una carpeta <binario>-<destino> por cada destino.
set -euo pipefail
bin=$1 kind=$2 version=$3
IN=$(cd "$4" && pwd); mkdir -p "$5"; OUT=$(cd "$5" && pwd)
ROOT=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
prefix=$bin-$version; [[ $kind == release ]] || prefix+=-$kind
for dir in "$IN/$bin"-*/; do
  target=$(basename "$dir"); target=${target#"$bin"-}
  name=$prefix-$target; ext=; [[ $target != windows-* ]] || ext=.exe
  mkdir "$T/$name"
  install -m 755 "$dir$bin$ext" "$T/$name/"
  # mbedTLS y, en el agente, FTXUI van enlazados en el binario: sus licencias tienen que acompanarlo.
  cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY.md" "$T/$name/"
  cp "$ROOT/third_party/mbedtls/LICENSE" "$T/$name/LICENSE-mbedtls"
  [[ $bin != ddbd ]] || cp "$ROOT/third_party/ftxui/LICENSE" "$T/$name/LICENSE-ftxui"
  if [[ $bin == ddb-dev ]]; then  # y las bibliotecas de C y C++ que enlaza Zig en cada sistema
    cp "$ROOT"/third_party/licenses/LICENSE-{zig,libcxx} "$T/$name/"
    cp "$ROOT/third_party/nlohmann/LICENSE" "$T/$name/LICENSE-nlohmann-json"
    case $target in
      windows-*) cp "$ROOT/third_party/licenses/LICENSE-mingw-w64" "$T/$name/" ;;
      linux-*) cp "$ROOT/third_party/licenses/LICENSE-musl" "$T/$name/" ;;
    esac
  fi
  if [[ $ext ]]; then (cd "$T" && zip -qr "$OUT/$name.zip" "$name")
  else tar -C "$T" --owner=0 --group=0 -czf "$OUT/$name.tar.gz" "$name"; fi
done
if [[ $bin == ddb-dev ]]; then
  bash "$ROOT/plugin/mcpb/pack.sh" "$version" "$IN" "$OUT" "$prefix"
  # El plugin baja el paquete de una version fija: si no es esta, los usuarios siguen con la anterior.
  plugin=$(jq -r .version "$ROOT/plugin/.claude-plugin/plugin.json")
  [[ $kind != release || $plugin == "$version" ]] || echo "::warning::plugin/.claude-plugin/plugin.json apunta a ddb-dev $plugin, no a $version"
fi
cd "$OUT" && sha256sum "$prefix"-* >SHA256SUMS
