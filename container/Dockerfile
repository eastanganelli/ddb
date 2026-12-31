# Entorno de desarrollo con ddb y los toolchains de .NET, C++, Python, Node/Electron y Rust.
#   docker build -t ddb-dev -f container/Dockerfile .
# Solo los agentes para copiar a cada equipo:
#   docker build --target agents -o dist -f container/Dockerfile .

FROM ubuntu:24.04 AS base
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates curl git jq unzip xz-utils python3 python3-pip \
      build-essential cmake ninja-build gdb gdbserver \
      g++-mingw-w64-x86-64-posix gcc-mingw-w64-x86-64-posix gdb-mingw-w64 gdb-mingw-w64-target \
      libicu74 \
 && rm -rf /var/lib/apt/lists/*
# Zig compila C/C++ para macOS y Linux arm64 (y los propios agentes).
RUN pip3 install --break-system-packages --no-cache-dir ziglang==0.17.1 cargo-zigbuild==0.25.1 \
 && printf '#!/bin/sh\nexec python3 -m ziglang "$@"\n' >/usr/local/bin/zig && chmod +x /usr/local/bin/zig

FROM base AS build
# Solo las fuentes: cambiar una receta o la documentacion no recompila los agentes.
COPY CMakeLists.txt build-all.sh /ddb/
COPY cmake /ddb/cmake
COPY src /ddb/src
COPY third_party /ddb/third_party
RUN cd /ddb && OUT=/dist WORK=/tmp/build bash build-all.sh

FROM scratch AS agents
COPY --from=build /dist/ /

FROM base AS dev
# .NET: SDK oficial de Microsoft.
COPY --from=mcr.microsoft.com/dotnet/sdk:10.0 /usr/share/dotnet /usr/share/dotnet
# Node (herramientas de compilacion; el que viaja con la app lo elige la receta).
COPY --from=node:24-bookworm-slim /usr/local/bin/node /usr/local/bin/node
COPY --from=node:24-bookworm-slim /usr/local/lib/node_modules /usr/local/lib/node_modules
# Rust
COPY --from=rust:1-slim-bookworm /usr/local/rustup /usr/local/rustup
COPY --from=rust:1-slim-bookworm /usr/local/cargo /usr/local/cargo
COPY --from=ghcr.io/astral-sh/uv:0.14.0 /uv /usr/local/bin/uv
ENV DOTNET_ROOT=/usr/share/dotnet DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 \
    RUSTUP_HOME=/usr/local/rustup CARGO_HOME=/usr/local/cargo \
    PATH=/usr/local/cargo/bin:/usr/share/dotnet:$PATH
RUN ln -s ../lib/node_modules/npm/bin/npm-cli.js /usr/local/bin/npm \
 && ln -s ../lib/node_modules/npm/bin/npx-cli.js /usr/local/bin/npx \
 && npm install -g --no-audit --no-fund @electron/packager@20.3.1 \
 && rustup target add x86_64-pc-windows-gnu aarch64-unknown-linux-gnu aarch64-apple-darwin x86_64-apple-darwin

# Debugger de .NET (licencia MIT) para cada destino. vsdbg no se puede redistribuir ni usar fuera de VS/VS Code.
ARG NETCOREDBG=3.2.0-1092
RUN set -eu; url=https://github.com/Samsung/netcoredbg/releases/download/$NETCOREDBG; d=/opt/ddb/netcoredbg; mkdir -p $d; cd /tmp; \
    curl -fsSLO $url/netcoredbg-win64.zip; unzip -q netcoredbg-win64.zip; mv netcoredbg $d/windows-x64; \
    curl -fsSL $url/netcoredbg-linux-amd64.tar.gz | tar xz; mv netcoredbg $d/linux-x64; \
    curl -fsSL $url/netcoredbg-linux-arm64.tar.gz | tar xz; mv netcoredbg $d/linux-arm64; \
    rm netcoredbg-win64.zip

COPY container/recipes /opt/ddb/recipes
COPY container/cmake/mingw.cmake cmake/zig.cmake /opt/ddb/cmake/
COPY container/ddb_live_output.c /opt/ddb/
COPY --chmod=755 container/ddb-dev /usr/local/bin/ddb-dev
COPY --from=build /dist /opt/ddb/agents
RUN ln -s "/opt/ddb/agents/linux-$([ "$(uname -m)" = aarch64 ] && echo arm64 || echo x64)/ddb" /usr/local/bin/ddb
# Montar un volumen aca conserva el emparejamiento al recrear el contenedor.
ENV DDB_HOME=/ddb-home
VOLUME /ddb-home
WORKDIR /work
CMD ["bash"]
