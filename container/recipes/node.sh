# Node.js. Viaja con su propio node: el equipo no necesita tenerlo instalado. shellcheck shell=bash
NODE_TARGET_VERSION=${NODE_TARGET_VERSION:-24}
npm_platform() { case $OS in windows) echo win32 ;; macos) echo darwin ;; *) echo linux ;; esac; }

# Dependencias para el sistema de destino, sin tocar el node_modules del proyecto.
npm_target() {
  npm_config_platform=$(npm_platform) npm_config_arch=$ARCH npm "$@" --os="$(npm_platform)" --cpu="$ARCH" --no-audit --no-fund --loglevel=error
}
project_build() {
  if jq -e '.scripts.build != null' "$SRC/package.json" >/dev/null; then
    [[ -d $SRC/node_modules ]] || (cd "$SRC" && if [[ -f package-lock.json ]]; then npm ci; else npm install; fi)
    (cd "$SRC" && npm run build)
  fi
}
copy_project() { tar -C "$SRC" --exclude=./node_modules --exclude=./.git --exclude=./.ddb -cf - . | tar -C "$1" -xf -; }

recipe_build() {
  need npm
  project_build
  mkdir -p "$OUT/app"
  copy_project "$OUT/app"
  if [[ -f $OUT/app/package-lock.json ]]; then (cd "$OUT/app" && npm_target ci --omit=dev)
  else (cd "$OUT/app" && npm_target install --omit=dev); fi

  local pkg cache bin=node
  case $OS in windows) pkg=node-win-$ARCH bin=node.exe ;; macos) pkg=node-darwin-$ARCH; [[ $ARCH != arm64 ]] || pkg=node-bin-darwin-arm64 ;; *) pkg=node-linux-$ARCH ;; esac
  cache=$WORK/runtime/$pkg-$NODE_TARGET_VERSION
  [[ -d $cache/node_modules/$pkg ]] || npm install --prefix "$cache" --force --no-save --no-audit --no-fund --loglevel=error "$pkg@$NODE_TARGET_VERSION"
  cp "$cache/node_modules/$pkg/bin/$bin" "$OUT/"
  EXE=$bin
  [[ -n $PROJECT ]] || PROJECT=$(jq -r '.main // "index.js"' "$SRC/package.json")
  [[ -f $OUT/app/$PROJECT ]] || die "no existe $PROJECT: indica --project <script>"
  RUN_ARGS=("app/${PROJECT#./}")
}
recipe_debug() {
  RUN_ARGS=(--inspect-brk=127.0.0.1:9230 "${RUN_ARGS[@]}")
  FORWARDS=(9229:9230)
}
recipe_launch() {
  jq -n --arg l "$SRC" --arg r "$(remote_dir)/app" '{name:"ddb: Node",type:"node",request:"attach",address:"127.0.0.1",port:9229,localRoot:$l,remoteRoot:$r,continueOnAttach:true}'
}
recipe_logs() { RUN_ARGS=(--enable-source-maps --trace-uncaught "${RUN_ARGS[@]}"); }
image_node() {
  DOCKERFILE="COPY --from=node:24-bookworm-slim /usr/local/bin/node /usr/local/bin/node
COPY --from=node:24-bookworm-slim /usr/local/lib/node_modules /usr/local/lib/node_modules
RUN ln -s ../lib/node_modules/npm/bin/npm-cli.js /usr/local/bin/npm \\
 && ln -s ../lib/node_modules/npm/bin/npx-cli.js /usr/local/bin/npx"
}
recipe_image() { image_node; }
