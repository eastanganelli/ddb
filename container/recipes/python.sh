# Python. Viaja con su propio interprete y dependencias (uv baja los del sistema de destino). shellcheck shell=bash
PYTHON_TARGET_VERSION=${PYTHON_TARGET_VERSION:-3.13}
uv_platform() {
  case $TARGET in
    windows-x64) echo x86_64-pc-windows-msvc ;;
    linux-x64) echo x86_64-manylinux_2_28 ;;
    linux-arm64) echo aarch64-manylinux_2_28 ;;
    macos-x64) echo x86_64-apple-darwin ;;
    macos-arm64) echo aarch64-apple-darwin ;;
  esac
}
uv_install() {  # solo wheels: no se puede compilar una extension para otro sistema
  uv pip install --quiet --python-platform "$(uv_platform)" --python-version "$PYTHON_TARGET_VERSION" --only-binary :all: "$@"
}
recipe_build() {
  need uv
  local key dir bin runtime=$WORK/runtime/python
  case $TARGET in
    windows-x64) key=windows-x86_64-none ;; linux-x64) key=linux-x86_64-gnu ;; linux-arm64) key=linux-aarch64-gnu ;;
    macos-x64) key=macos-x86_64-none ;; macos-arm64) key=macos-aarch64-none ;;
  esac
  find_runtime() { find "$runtime" -maxdepth 1 -type d -name "cpython-$PYTHON_TARGET_VERSION.*-$key" 2>/dev/null | sort -V | tail -1 || true; }
  dir=$(find_runtime)
  if [[ -z $dir ]]; then
    # uv puede avisar que no logra ejecutar un Python de otro sistema: lo que importa es que quede extraido.
    UV_PYTHON_INSTALL_DIR=$runtime uv python install --no-bin "cpython-$PYTHON_TARGET_VERSION-$key" || true
    dir=$(find_runtime)
    [[ -n $dir ]] || die "no se pudo descargar Python para $TARGET"
  fi
  find "$dir" -xtype l -delete  # en el de Windows, uv deja un enlace roto que corta la copia
  cp -rL "$dir" "$OUT/python"
  if [[ $OS == windows ]]; then bin=python/python.exe; else bin=python/bin/python3; fi
  [[ -f $OUT/$bin ]] || die "Python incompleto en $dir"
  EXE=$bin

  mkdir -p "$OUT/app" "$OUT/site"
  tar -C "$SRC" --exclude=./.git --exclude=./.ddb --exclude=./.venv --exclude=./venv --exclude=__pycache__ -cf - . | tar -C "$OUT/app" -xf -
  if [[ -f $SRC/requirements.txt ]]; then uv_install --target "$OUT/site" -r "$SRC/requirements.txt"
  elif [[ -f $SRC/pyproject.toml ]]; then uv_install --target "$OUT/site" -r "$SRC/pyproject.toml"; fi

  if [[ -z $PROJECT ]]; then
    local f; for f in main.py app.py __main__.py; do [[ -f $SRC/$f ]] && { PROJECT=$f; break; }; done
  fi
  [[ -n $PROJECT && -f $SRC/$PROJECT ]] || die "no encontre main.py ni app.py: indica --project <script.py>"
  ENVS=(PYTHONPATH=site PYTHONUTF8=1 PYTHONDONTWRITEBYTECODE=1)
  RUN_ARGS=(-u "app/$PROJECT")
}
recipe_debug() {
  uv_install --target "$OUT/.ddb/debugpy" debugpy
  local sep=:; [[ $OS != windows ]] || sep=';'
  ENVS[0]="PYTHONPATH=site$sep.ddb/debugpy"
  RUN_ARGS=(-u -m debugpy --listen 127.0.0.1:5679 --wait-for-client "app/$PROJECT")
  FORWARDS=(5678:5679)
}
recipe_launch() {
  jq -n --arg l "$SRC" --arg r "$(remote_dir)/app" '{name:"ddb: Python",type:"debugpy",request:"attach",connect:{host:"127.0.0.1",port:5678},pathMappings:[{localRoot:$l,remoteRoot:$r}],justMyCode:true}'
}
recipe_logs() { ENVS+=(PYTHONFAULTHANDLER=1); }
recipe_image() { DOCKERFILE="COPY --from=ghcr.io/astral-sh/uv:0.14.0 /uv /usr/local/bin/uv"; }   # igual que en container/Dockerfile
