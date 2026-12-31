#!/usr/bin/env bash
# Prueba ddb-dev init y el lanzador, sin construir imagenes. Uso: tests/init.sh
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); FAILS=0
trap 'rm -rf "$T"' EXIT
dev()  { DDB_RECIPES=$ROOT/container/recipes bash "$ROOT/container/ddb-dev" "$@" </dev/null; }
host() { (cd "$P" && env -u DDB_RECIPES PATH="$T/bin:$PATH" bash "$ROOT/container/ddb-dev" "$@" </dev/null); }
ok()   { if eval "$2"; then echo "  ok    $1"; else echo "  FALLA $1"; FAILS=$((FAILS+1)); fi; }
has()  { grep -qF -- "$1" "$T/out"; }
P=$T/mi-app; mkdir -p "$P" "$T/bin"

echo "Generar"
touch "$P/CMakeLists.txt"
dev init "$P" >"$T/out" 2>&1; ok "sin terminal pide --target" '[ $? -ne 0 ] && has "indica --target"'
dev init "$P" --target windows-x64 >"$T/out" 2>&1
ok "detecta C++ y crea compose.yaml" 'grep -q "g++-mingw-w64-x86-64-posix" $P/compose.yaml && grep -q "working_dir: /work/mi-app" $P/compose.yaml'
echo propio >"$P/compose.yaml"
dev init "$P" --target windows-x64 >"$T/out" 2>&1; ok "no pisa el que hay" '[ $? -ne 0 ] && [ "$(cat $P/compose.yaml)" = propio ]'
dev init "$P" --target windows-x64 --force >"$T/out" 2>&1; ok "--force lo reemplaza" 'grep -q "^services:" $P/compose.yaml'
rm "$P/compose.yaml"; touch "$P/docker-compose.yml"
dev init "$P" --target windows-x64 --force >"$T/out" 2>&1; ok "no tapa un docker-compose.yml" '[ $? -ne 0 ] && [ ! -e $P/compose.yaml ]'
rm "$P/docker-compose.yml"
dev init "$P" --target windows-x64 --stdout >"$T/out" 2>&1; ok "--stdout no escribe" 'has "services:" && [ ! -e $P/compose.yaml ]'
ok "Ctrl+C llega a la app (init: true)" 'has "init: true"'
dev init "$P" --target windows-x64 --image $'x\n  privileged: true' >"$T/out" 2>&1; ok "rechaza --image con saltos de linea" '[ $? -ne 0 ]'
dev init "$P" --target windows-x64 --id 'a: b' >"$T/out" 2>&1; ok "rechaza --id invalido" '[ $? -ne 0 ]'
dev init "$P" --target macos-arm64 --break >"$T/out" 2>&1; ok "--break sin soporte" '[ $? -ne 0 ] && has "no esta soportado"'

echo "Todos los lenguajes y destinos"
check() {  # genera y, si esta Docker Compose, valida
  local f=$T/$1-$2 rc=0
  dev init "$P" --lang $1 --target $2 --stdout >"$f.yaml" 2>"$f.out" || rc=1
  if [[ -n $COMPOSE ]]; then
    docker compose -f "$f.yaml" config >"$f.out" 2>&1 || rc=1
    ! grep -qi 'variable is not set' "$f.out" || rc=1
  fi
  echo $rc >"$f.rc"
}
COMPOSE=; ! docker compose version >/dev/null 2>&1 || COMPOSE=1
for l in cpp rust dotnet python node electron; do
  for t in windows-x64 linux-x64 linux-arm64 macos-arm64 macos-x64; do [[ $l/$t == electron/macos-* ]] || check $l $t & done; wait
done
for l in cpp rust dotnet python node electron; do for t in windows-x64 linux-x64 linux-arm64 macos-arm64 macos-x64; do
  [[ $l/$t != electron/macos-* ]] || continue
  ok "$l $t" '[ "$(cat $T/$l-$t.rc)" = 0 ]'
  # Las versiones estan repetidas en container/Dockerfile: tienen que coincidir.
  while read -r v; do ok "$l: $v figura en container/Dockerfile" 'grep -qF -- "$v" $ROOT/container/Dockerfile'
  done < <([[ $t != linux-arm64 ]] || { grep -oE -- '--from=[^ ]+|[a-z@/-]+==?[0-9.]+|@electron/packager@[0-9.]+' "$T/$l-$t.yaml"; })
done; done
v=$(dev init "$P" --lang dotnet --target linux-x64 --break --stdout | grep -oE 'download/[^/]+' | cut -d/ -f2)
ok "netcoredbg: $v" 'grep -qF "NETCOREDBG=$v" $ROOT/container/Dockerfile'

echo "Lanzar desde la maquina"
printf '#!/bin/sh\nprintf "[%%s]" "$@"; echo\n' >"$T/bin/docker"; chmod +x "$T/bin/docker"
host debug >"$T/out" 2>&1; ok "sin compose.yaml sugiere init" '[ $? -ne 0 ] && has "ddb-dev init"'
host init --target linux-x64 --image otra:1 >"$T/out" 2>&1
ok "init monta el proyecto y usa --image" 'has "[$P:/work/mi-app]" && has "[otra:1][ddb-dev][init]"'
touch "$P/compose.yaml"
host debug --break -- "con espacios" >"$T/out" 2>&1; ok "debug pasa los argumentos" 'has "[run][--rm][dev][ddb-dev][debug][--break][--][con espacios]"'
ok "construye la imagen la primera vez" 'has "[build][dev]"'
touch -d '1 minute ago' "$P/compose.yaml"; host debug >"$T/out" 2>&1; ok "no la reconstruye si nada cambio" '! has "[build]" && has "[run]"'
touch -d '1 minute' "$P/compose.yaml"; host debug >"$T/out" 2>&1; ok "la reconstruye si cambio compose.yaml" 'has "[build][dev]"'
host ddb devices >"$T/out" 2>&1; ok "ddb" 'has "[dev][ddb][devices]"'
host shell >"$T/out" 2>&1; ok "shell" 'has "[dev][bash]"'
host otra >"$T/out" 2>&1; ok "rechaza un comando desconocido" '[ $? = 2 ]'

((FAILS == 0)) && echo "Todo bien" || { echo "$FAILS fallas"; exit 1; }
