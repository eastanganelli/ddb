#!/bin/sh
# Un .mcpb distingue sistemas, pero no arquitecturas: en Linux y macOS se elige aca.
case $(uname -s) in Darwin) os=macos ;; *) os=linux ;; esac
case $(uname -m) in arm64 | aarch64) arch=arm64 ;; *) arch=x64 ;; esac
bin=$(dirname "$0")/$os-$arch/ddb-dev
[ -x "$bin" ] || chmod +x "$bin"
# Las apps graficas de macOS no reciben el PATH de la terminal, y ddb-dev busca docker ahi.
PATH=$PATH:/usr/local/bin:/opt/homebrew/bin:$HOME/.docker/bin
export PATH
exec "$bin" mcp "$@"
