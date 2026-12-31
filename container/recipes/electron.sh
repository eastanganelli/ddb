# Electron, empaquetado con @electron/packager. shellcheck shell=bash
source "$RECIPES/node.sh"
recipe_build() {
  need npm electron-packager
  # El .app de macOS usa enlaces simbolicos y exige rehacer la firma: ddb todavia no lo cubre.
  [[ $OS != macos ]] || unsupported "empaquetar"
  export ELECTRON_SKIP_BINARY_DOWNLOAD=1   # el binario para Linux del contenedor no hace falta
  project_build
  local stage=$WORK/electron-src dist=$WORK/electron-out
  rm -rf "$stage" "$dist"; mkdir -p "$stage"
  copy_project "$stage"
  if [[ -f $stage/package-lock.json ]]; then (cd "$stage" && npm_target ci); else (cd "$stage" && npm_target install); fi
  electron-packager "$stage" "$ID" --platform="$(npm_platform)" --arch="$ARCH" --out="$dist" --overwrite
  cp -r "$dist/$ID-$(npm_platform)-$ARCH/." "$OUT/"
  EXE=$ID; [[ $OS != windows ]] || EXE+=.exe
}
recipe_debug() {
  RUN_ARGS=(--inspect-brk=127.0.0.1:9230 --remote-debugging-port=9223)
  FORWARDS=(9229:9230 9222:9223)
}
recipe_launch() {
  jq -n --arg l "$SRC" --arg r "$(remote_dir)/resources/app" '[
    {name:"ddb: Electron (principal)",type:"node",request:"attach",address:"127.0.0.1",port:9229,localRoot:$l,remoteRoot:$r,continueOnAttach:true},
    {name:"ddb: Electron (ventana)",type:"chrome",request:"attach",address:"127.0.0.1",port:9222,webRoot:$l,timeout:60000}]'
}
# Lleva a stderr los console.log de las ventanas, que normalmente solo se ven en DevTools.
recipe_logs() { ENVS=(ELECTRON_ENABLE_LOGGING=1 ELECTRON_ENABLE_STACK_DUMPING=1); }
recipe_image() {
  [[ $OS != macos ]] || unsupported "empaquetar"
  image_node
  DOCKERFILE+=" \\
 && npm install -g --no-audit --no-fund @electron/packager@20.3.1"   # igual que en container/Dockerfile
}
