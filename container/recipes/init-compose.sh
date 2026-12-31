# ddb-dev init: arma un compose.yaml. Que lleva la imagen lo dice recipe_image, en cada receta. shellcheck shell=bash
source "$RECIPES/$LANG_.sh"

render_compose() {
  local APT=() DOCKERFILE= image=${IMAGE:-ghcr.io/eastanganelli/ddb:latest}
  recipe_image
  cat <<Y
# Generado por ddb-dev init: $LANG_ para $TARGET. Se puede editar.
#   ddb-dev debug    compila, instala y muestra los logs
#   ddb-dev shell    abre una terminal en el contenedor (o: docker compose run --rm dev)
services:
  dev:
    build:
      dockerfile_inline: |
Y
  # Compose interpola los \$ tambien aca: van dobles.
  {
    echo "FROM $image"
    if ((${#APT[@]})); then
      printf '%s\n' "RUN apt-get update && apt-get install -y --no-install-recommends \\" "      ${APT[*]} \\" " && rm -rf /var/lib/apt/lists/*"
    fi
    [[ -z $DOCKERFILE ]] || printf '%s\n' "$DOCKERFILE"
  } | sed 's/\$/$$/g; s/^/        /'
  cat <<Y
    working_dir: /work/$ID
    volumes:
      - .:/work/$ID
      - ddb-home:/ddb-home
      - cache:/root
    init: true   # sin esto, Ctrl+C no corta
    stdin_open: true
    tty: true
    # En un host Linux, permite que ddb encuentre los equipos solo:
    # network_mode: host
volumes:
  # Guarda el emparejamiento. Es el mismo para todos los proyectos: ddb-dev lo crea si falta.
  ddb-home:
    name: ddb-home
    external: true
  # Paquetes descargados (NuGet, npm, cargo, uv): se puede borrar.
  cache:
Y
}

init_compose() {
  local file=$SRC/compose.yaml f yaml with_debugger answer
  # Todo esto termina dentro del YAML.
  [[ $ID =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ && $ID != *. && ${#ID} -le 64 ]] || die "--id invalido: usa letras, numeros, punto, guion y guion bajo"
  [[ -z $IMAGE || $IMAGE =~ ^[A-Za-z0-9][A-Za-z0-9._/:@-]*$ ]] || die "--image invalida: $IMAGE"
  declare -F recipe_image >/dev/null || die "la receta de $LANG_ no define recipe_image: init no la soporta"
  if [[ -z $STDOUT ]]; then
    for f in compose.yml docker-compose.yaml docker-compose.yml; do
      [[ ! -e $SRC/$f ]] || die "ya existe $f: usa --stdout y sumale el servicio a mano"
    done
    [[ ! -e $file && ! -L $file || -n $FORCE ]] || die "ya existe compose.yaml: usa --force para reemplazarlo o --stdout para verlo"
  fi

  yaml=$(render_compose)
  if [[ -z $BREAK && -t 0 ]]; then  # se pregunta solo si cambia algo
    with_debugger=$(BREAK=1 render_compose 2>/dev/null) || with_debugger=$yaml
    if [[ $with_debugger != "$yaml" ]]; then
      read -rp "¿Sumar el debugger, para usar breakpoints (--break)? [s/N] " answer || true
      [[ $answer != [sS]* ]] || yaml=$with_debugger
    fi
  fi
  [[ -z $STDOUT ]] || { printf '%s\n' "$yaml"; return; }
  rm -f "$file"
  printf '%s\n' "$yaml" >"$file"
  # El contenedor corre como root: que el archivo quede a nombre del dueno del proyecto.
  chown --reference="$SRC" "$file" 2>/dev/null || true
  cat <<M
[$LANG_] compose.yaml listo, para $TARGET. En tu maquina, desde la carpeta del proyecto:
  ddb-dev ddb pair <IP:PUERTO>    solo la primera vez
  ddb-dev debug
Sin ddb-dev instalado: "docker volume create ddb-home" una vez, y "docker compose run --rm dev"
abre una terminal donde usar ddb y ddb-dev.
M
}
