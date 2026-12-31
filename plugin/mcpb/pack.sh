#!/usr/bin/env bash
# Arma los dos .mcpb de ddb-dev. Uso: pack.sh <version> <entrada> <salida> <prefijo>
# En <entrada> hay una carpeta ddb-dev-<destino> por cada destino.
#   claude-code     lo baja el plugin; usa la carpeta donde se abrio Claude Code
#   claude-desktop  se instala a mano; pide la carpeta del proyecto
set -euo pipefail
version=$1 IN=$(cd "$2" && pwd) OUT=$(cd "$3" && pwd) prefix=$4
ROOT=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir "$T/server"
for dir in "$IN"/ddb-dev-*/; do
  target=$(basename "$dir"); target=${target#ddb-dev-}
  mkdir "$T/server/$target"; install -m 755 "$dir"ddb-dev* "$T/server/$target/"
done
install -m 755 "$ROOT/plugin/mcpb/start.sh" "$T/server/"
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY.md" "$ROOT"/third_party/licenses/LICENSE-* "$T/"
cp "$ROOT/third_party/mbedtls/LICENSE" "$T/LICENSE-mbedtls"
cp "$ROOT/third_party/nlohmann/LICENSE" "$T/LICENSE-nlohmann-json"
for app in claude-code claude-desktop; do
  jq -n --arg v "$version" --arg app "$app" '
    (if $app == "claude-desktop" then ["${user_config.carpeta}"] else [] end) as $folder |
    {
      manifest_version: "0.3", name: "ddb-dev", display_name: "ddb-dev", version: $v,
      description: "Mira y compila un proyecto de escritorio en su contenedor, y devuelve los errores del compilador",
      long_description: "Necesita Docker con Compose 2.17 o posterior, iniciado, y un compose.yaml creado con \"ddb-dev init\". Solo accede a la carpeta elegida, y no puede ejecutar nada en la otra PC.",
      author: {name: "eastanganelli"}, repository: {type: "git", url: "https://github.com/eastanganelli/ddb.git"}, license: "MIT",
      server: {
        type: "binary", entry_point: "server/start.sh",
        mcp_config: {
          command: "sh", args: (["${__dirname}/server/start.sh"] + $folder),
          platform_overrides: {win32: {command: "${__dirname}/server/windows-x64/ddb-dev.exe", args: (["mcp"] + $folder)}}
        }
      },
      tools: [{name: "inspect", description: "Archivos del proyecto y como se compila"}, {name: "build", description: "Compila y devuelve los errores"}],
      compatibility: {platforms: ["darwin", "win32", "linux"]}
    } + if $app == "claude-desktop" then {user_config: {carpeta: {
      type: "directory", title: "Carpeta del proyecto", description: "La que tiene el compose.yaml de ddb-dev", required: true}}} else {} end
  ' >"$T/manifest.json"
  rm -f "$OUT/$prefix-$app.mcpb"
  (cd "$T" && zip -qr "$OUT/$prefix-$app.mcpb" .)
done
