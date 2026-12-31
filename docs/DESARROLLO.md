# Guía de desarrollo

- [Arquitectura](#arquitectura)
- [Estructura del repositorio](#estructura-del-repositorio)
- [Compilar](#compilar)
- [Probar](#probar)
- [Integración continua y releases](#integración-continua-y-releases)
- [Qué está probado](#qué-está-probado)
- [Protocolo](#protocolo)
- [Decisiones de diseño](#decisiones-de-diseño)
- [Agregar un lenguaje](#agregar-un-lenguaje)
- [Agregar un comando](#agregar-un-comando)
- [Límites conocidos](#límites-conocidos)
- [Pendientes](#pendientes)

## Arquitectura

`ddb-dev` son dos programas con el mismo nombre. El que instala el desarrollador en su máquina (`src/ddb-dev`, C++) es solo un lanzador: prepara el contenedor del proyecto y repite el comando adentro. El del contenedor (`container/ddb-dev`, bash) hace el trabajo.

```
 Contenedor Linux                                    PC de prueba (Windows, macOS, Linux)
┌──────────────────────────────┐                    ┌──────────────────────────────┐
│ ddb-dev (bash)               │                    │ ddbd (C++)                   │
│   detecta, compila, empaqueta│                    │   apps/<id>/files            │
│   recipes/<lenguaje>.sh      │                    │   apps/<id>/log.txt          │
│        │                     │   TLS 1.2 mutuo    │        │                     │
│        ▼                     │   puerto 47800     │        ▼                     │
│ ddb (C++) ───────────────────┼───────────────────►│ app (y debugger, si --break) │
└──────────────────────────────┘                    └──────────────────────────────┘
```

La regla central: **el agente no sabe de lenguajes ni frameworks**. Recibe archivos, lanza un ejecutable, devuelve su salida y une puertos. Todo lo específico vive en las recetas del contenedor. Si un cambio obliga a que `ddbd` distinga .NET de Python, va en el lugar equivocado.

En `--break`, el debugger viaja como parte de los archivos de la app, en `.ddb/`.

## Estructura del repositorio

```
src/common/     compartido por ddb y ddbd
  channel       identidad, TLS, emparejamiento y tramas
  net           sockets con RAII, para Winsock y POSIX
  relay         une un canal con un socket local (túneles, stdio)
  discovery     mDNS: anunciar y buscar
  trust         lista de equipos emparejados
  util          rutas UTF-8, archivos, SHA-256, validación
src/ddb/        CLI
src/ddb-dev/    lanzador para la máquina de desarrollo
  docker        lo que comparten el lanzador y el servidor MCP
  mcp           servidor MCP por stdio
  command_*     buscar y ejecutar docker (posix, win)
src/ddbd/       agente
  apps          instalación incremental, inicio, logs
  process_*     lanzar y matar árboles de procesos (posix, win)
  debug_output  captura de OutputDebugString (Windows)
  autostart     inicio con la sesión
  pairing       ofrecer un código y esperar a una computadora
  activity      mensajes del agente, a stdout o a la interfaz
  ui            interfaz de consola, con FTXUI
container/      Dockerfile (completo), Dockerfile.slim, ddb-dev, recetas y ddb_live_output.c
cmake/zig.cmake compilación cruzada con Zig
tests/          e2e.sh, init.sh, launcher.py, mcp.py, hostile.cpp y fake_docker.cpp
.github/        pipelines y empaquetado de releases
plugin/         plugin de Claude Code y paquetes .mcpb; el catálogo está en .claude-plugin/
third_party/    mbedTLS, FTXUI, mdns, nlohmann/json y licencias de lo que enlaza Zig
```

Convenciones:

- C++17, sin dependencias fuera de `third_party/`.
- Errores con la excepción `Error`; el mensaje es para el usuario, en español.
- Todas las cadenas son UTF-8. Las rutas nativas existen solo como `fs::path`: convertí con `to_path` y `to_utf8`, nunca con `path.string()` en código que compile para Windows.
- Lo específico de un sistema va detrás de `#ifdef` en `util` y `net`, o en archivos separados (`process_*`).
- Identificadores en inglés; comentarios, mensajes y documentación en español.

## Compilar

**Los cinco destinos**, con Docker:

```bash
docker build --target agents -o dist -f container/Dockerfile .
```

o sin Docker, con CMake 3.20 o posterior, Ninja y [Zig](https://ziglang.org) 0.17:

```bash
./build-all.sh                 # todos, en dist/
./build-all.sh windows-x64     # uno solo
BINS=ddbd ./build-all.sh       # solo el agente
BUILD_TYPE=Debug ./build-all.sh linux-x64   # sin optimizar y con símbolos
```

**Para desarrollar**, en Linux con GCC o Clang:

```bash
cmake -S . -B build/dev -G Ninja -DCMAKE_BUILD_TYPE=Debug -DDDB_TESTS=ON \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined" -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined"
cmake --build build/dev
```

MSVC no está probado.

**Las recetas sin reconstruir la imagen**: `DDB_RECIPES` apunta a la carpeta de recetas y `DDB_SHARE` a la raíz de los recursos (`cmake/`, `netcoredbg/`, `ddb_live_output.c`).

```bash
docker run -it --rm -v ddb-home:/ddb-home -v "$PWD:/src" -e DDB_RECIPES=/src/container/recipes \
  -v "$PWD/mi-app:/work/mi-app" -w /work/mi-app ddb-dev bash /src/container/ddb-dev debug
```

## Probar

```bash
tests/e2e.sh build/dev
```

Levanta un agente y una CLI con carpetas temporales. Cubre emparejamiento, mDNS, instalación incremental, ciclo de vida, túneles, `exec` y seguridad. `ddb-hostile`, que se compila con `DDB_TESTS=ON`, manda al agente pedidos que la CLI nunca mandaría. Necesita Python 3 y los puertos 47811, 47812, 47821 y 47822 libres.

Corré las pruebas también con el binario de release, porque usa otra biblioteca estándar (libc++ y musl) y ya mostró un error que con GCC no aparecía:

```bash
./build-all.sh linux-x64 && tests/e2e.sh dist/linux-x64
```

**Agente de Windows desde Linux**, con Wine:

```bash
env -i HOME="$HOME" PATH=/usr/bin:/bin LANG=C.UTF-8 WINEPREFIX=/tmp/wine WINEDEBUG=-all \
  wine dist/windows-x64/ddbd.exe --port 47900 --allow-admin
```

`LANG` en UTF-8 hace falta para nombres de archivo con acentos. Si el agente y la CLI corren en la misma máquina, los puertos local y remoto de un túnel tienen que ser distintos.

`ddb-dev init` tiene su propia prueba, que no construye imágenes. Si está Docker Compose, valida además cada YAML generado:

```bash
tests/init.sh
```

El lanzador se prueba con un `docker` simulado (`fake-docker`, que se compila con `DDB_TESTS=ON`), que anota los argumentos que recibe. Necesita Python 3 y no necesita Docker:

```bash
tests/launcher.py build/dev/ddb-dev build/dev/fake-docker
tests/mcp.py build/dev/ddb-dev build/dev/fake-docker      # el servidor MCP
```

Para el binario de Windows, desde Linux con Wine:

```bash
DDB_TESTS=ON BINS="ddb-dev fake-docker" ./build-all.sh windows-x64
RUNNER=wine tests/launcher.py dist/windows-x64/ddb-dev.exe dist/windows-x64/fake-docker.exe
```

No hay pruebas automáticas de lo que compilan las recetas ni del lanzador con un Docker real. Eso se revisa a mano, en cada sistema:

1. En una carpeta con espacios y acentos, con un proyecto de C++: `ddb-dev init`, elegir el destino con el menú y ver que aparece `compose.yaml`. Repetir con `--force` y cortar el menú con Ctrl+C.
2. `ddb-dev build` dos veces: solo la primera construye la imagen. En Windows, desde PowerShell, cmd y Windows Terminal.
3. `ddb-dev ddb pair <IP:PUERTO>`, `ddb-dev run -- "con espacios" ñandú` y `ddb-dev debug`: el log aparece en vivo y la app recibe los argumentos.
4. Ctrl+C durante el log y durante la construcción de la imagen: vuelve el prompt y `docker ps` no muestra contenedores del proyecto.
5. `ddb-dev shell`, y adentro `exit 7`: el código de salida es 7 (`$LASTEXITCODE`, `%ERRORLEVEL%` o `$?`).
6. Con Docker Desktop cerrado, `ddb-dev run` avisa que no responde.

## Integración continua y releases

Los pipelines corren solo al subir un tag, que dice qué compilar, cómo y con qué versión:

```
<ddb|ddbd|ddb-dev>-<release|debug>-<X.Y.Z>        por ejemplo: ddbd-release-1.0.5
```

| Tag | Qué publica |
|---|---|
| `ddbd-release-1.0.5` | release con el agente para los cinco destinos |
| `ddb-release-1.0.5` | release con la CLI para Linux x64 y arm64, e imagen `ghcr.io/eastanganelli/ddb:1.0.5` y `:latest` |
| `ddb-dev-release-1.0.5` | release con el lanzador para los cinco destinos |
| `ddbd-debug-1.0.5` | lo mismo que `ddbd-release`, sin optimizar y con símbolos; el release queda como preliminar |
| `ddb-dev-debug-1.0.5` | ídem para el lanzador |
| `ddb-debug-1.0.5` | ídem para la CLI; la imagen es `:1.0.5-debug` y no mueve `:latest` |

```bash
git tag ddbd-release-1.0.5
git push origin ddbd-release-1.0.5
```

Antes de publicar, `build.yml` corre `tests/e2e.sh` en Linux x64 y ejecuta el binario con `--help` en cada sistema real. Con `ddb-dev` corre además `tests/init.sh` y, en cada sistema real, `tests/launcher.py` y `tests/mcp.py`. Si algo falla, no se publica nada.

- `ddb` se publica solo para Linux porque corre dentro del contenedor. Los destinos de cada uno están en `ddb.yml`, `ddbd.yml` y `ddb-dev.yml`.
- `ddb-dev` usa por defecto la imagen `:latest`, que solo mueve un tag `ddb-release-*`: publicá primero ese si cambió algo de `container/`.
- `ddb`, `ddbd` y `ddb-dev` llevan versiones separadas. `ddb-dev --version` muestra la del tag.
- El release de `ddb-dev` lleva además dos `.mcpb`. El plugin de Claude Code baja el suyo de una versión fija: antes de subir un `ddb-dev-release-*`, poné esa versión en los tres lugares de `plugin/.claude-plugin/plugin.json`. Hasta que el release exista, el plugin no se puede instalar. El protocolo no tiene número de versión: si cambia, publicá los dos.
- GitHub no dispara ningún pipeline si se suben más de tres tags en un mismo push.
- Cada release lleva un `.zip` (Windows) o `.tar.gz` por destino, con sus licencias, y `SHA256SUMS`. Los binarios no están firmados.
- La versión de Zig está en `build.yml`, `container/Dockerfile` y `native-common.sh`: cambiala en los tres. Las demás versiones de herramientas se repiten en `container/Dockerfile` y en `recipe_image`; `tests/init.sh` avisa si difieren.

La imagen publicada sale de `container/Dockerfile.slim`, para amd64 y arm64.

## Qué está probado

Estado al 31 de diciembre de 2026.

| | Windows (Wine 9) | Linux x64 | macOS |
|---|---|---|---|
| Agente: emparejar, instalar, iniciar, logs | sí | sí, con pruebas automáticas | no, solo compila |
| C++ | `run`, `debug`, `--break` | `run`, `debug`, `--break` | no, solo compila |
| Node | `run`, `debug`, `--break` | `run`, `debug`, `--break` | no, solo compila |
| Rust | no, solo compila | `run`, `debug`, `--break` | no |
| Python | no, solo compila | `run`, `debug`, `--break` (a) | no, solo compila |
| .NET | no, solo compila (b) | `run`, `debug`, `--break` | no, solo compila |
| Electron | no, solo empaqueta | no, solo empaqueta | no soportado |

(a) `--break` se probó con un Python local; `run` y `debug`, con el que descarga `uv`.
(b) Incluye un proyecto con WPF y WinForms.

Otras salvedades:

- **En Windows y macOS reales** solo se comprobó, también en GitHub Actions, que `ddb` y `ddbd` arrancan con `--help`. Firewall, SmartScreen, Defender y ventanas gráficas están sin verificar.
- **Dockerfile:** se construyó en x64 con las imágenes oficiales. En arm64 no se probó.
- **Imagen liviana:** se probó en amd64, con C++ sumado encima.
- **`ddb-dev init`:** en Linux x64 con Docker Desktop se construyeron las imágenes y se compiló un proyecto mínimo de cada lenguaje para Windows, y además C++ para macOS y Linux x64, Rust para Linux arm64 y .NET para Linux x64.
- **Lanzador `ddb-dev`, en Linux x64** con Docker Desktop y Compose 5.8.1, en una carpeta con espacios, coma y acentos: `init` (con y sin menú), `build`, `ddb pair`, `run`, `debug` y `shell` con un proyecto de C++ y un agente en la misma máquina. Ctrl+C con terminal, sin terminal y durante la construcción de la imagen: no quedan contenedores.
- **Lanzador en Windows:** solo con Wine 8 y un `docker` simulado, sin probar Ctrl+C. En Windows y macOS, con Docker Desktop, no se probó: los pasos están en [Probar](#probar). En WSL, tampoco.
- **En GitHub Actions**, con `ddb-dev-release-0.0.1`, pasaron las pruebas del lanzador con un `docker` simulado en Windows, Linux (x64 y arm64) y macOS (x64 y arm64) reales.
- **Servidor MCP:** en Linux x64, `inspect` y `build` con Docker real y un proyecto de C++, y el paquete `.mcpb` instalado como plugin en Claude Code 2.1.358, que lo muestra conectado. En Windows, solo con Wine y un `docker` simulado. Sin probar: el paquete de Claude Desktop, la descarga del plugin desde un release, macOS y Windows reales.
- **Breakpoints:** se probaron con GDB y con clientes de prueba del inspector y de debugpy y, en .NET, un cliente de prueba de `netcoredbg`, no desde VS Code.
- **Interfaz del agente:** se probó en Linux x64, dentro de `screen`, con teclado y mouse. No tiene pruebas automáticas ni se probó en Windows o macOS.
- **linux-arm64:** solo se comprobó, en GitHub Actions, que `ddb` y `ddbd` arrancan con `--help`.

## Protocolo

Cada operación abre una conexión TCP propia al puerto del agente (47800 por defecto).

**Trama:** 4 bytes de longitud (big-endian, máximo 1 MiB), 1 byte de tipo y el contenido.

| Tipo | Contenido |
|---|---|
| 1 `Request` | campos |
| 2 `Ok` | campos |
| 3 `Error` | un campo, con el mensaje |
| 4 `Data` | bytes sin formato |
| 5 `End` | vacío |
| 6 `Exit` | un campo, con el código de salida |

Un *campo* es una longitud de 4 bytes seguida de esos bytes. El primer campo de `Request` es el comando.

| Comando | Campos | Respuesta |
|---|---|---|
| `info` | | `Ok` nombre, sistema, arquitectura |
| `install`, `push` | app, subcarpeta | ver abajo |
| `set-exe` | app, ruta | `Ok` |
| `start` | app, exe, N, N variables, argumentos | `Ok` pid |
| `exec` | igual que `start` | `Ok`, túnel, `Exit` |
| `logs` | app, `1` para seguir | `Data`…, `Exit` o `End` |
| `stop` | app | `Ok` `1` si estaba corriendo |
| `apps` | | `Ok` pares id, estado |
| `path` | app | `Ok` carpeta |
| `forward` | puerto | `Ok`, túnel |
| `uninstall` | app | `Ok` |

**Instalación:**

1. La CLI manda un `Request` por archivo (ruta, tamaño, SHA-256, ejecutable) y `End`.
2. El agente compara con lo que tiene y responde `Ok` con los índices que le faltan, en tandas, y `End`.
3. La CLI manda cada archivo como `Data`… `End`.
4. El agente verifica los hashes en `staging/`, recién entonces detiene la app, borra lo obsoleto y mueve los archivos.
5. Responde `Ok` con enviados, bytes, borrados y si detuvo la app.

**Túnel:** `Data` en ambos sentidos, `Ok` con la cantidad de bytes entregados como confirmación y `End` al cerrar.

El protocolo no tiene número de versión: si cambia, hay que actualizar la imagen y los agentes juntos.

## Decisiones de diseño

**Emparejamiento con ECJPAKE.** Un código de 6 dígitos es adivinable si se puede probar sin límite. ECJPAKE, que ya viene en mbedTLS, obliga a probar en línea, y el agente corta a los 3 intentos. Por ese canal se intercambian las huellas de los certificados. No hay criptografía propia, y conviene que siga así.

**Certificados fijados, sin CA.** Cada lado tiene una clave P-256 y un certificado autofirmado. La identidad es su SHA-256. Lo que anuncia mDNS es solo una pista para ubicar el equipo.

**TLS 1.2 y no 1.3.** En mbedTLS 3.6, TLS 1.3 depende de un estado global (PSA) que exige bloqueos entre hilos.

**El agente corre en la sesión del usuario, no como servicio.** Un servicio de Windows vive en la sesión 0 y sus ventanas no se ven. Por eso `autostart` usa la clave `Run` de HKCU, un LaunchAgent o `~/.config/autostart`.

**Procesos.** En Windows, cada app va en un Job con `KILL_ON_JOB_CLOSE`: `stop` mata todo el árbol y nada queda huérfano. En POSIX se usa un grupo de procesos, con SIGTERM y, a los 3 segundos, SIGKILL. Solo se heredan los descriptores necesarios.

**Logs a un archivo.** stdout y stderr van a `log.txt` y `logs -f` lo sigue. Sin consola, C y C++ acumulan la salida; por eso en debug se enlaza `ddb_live_output.c`, que desactiva ese buffer sin tocar el código del usuario.

**`relay` nunca se bloquea escribiendo del lado local.** Si el proceso remoto deja de leer porque él mismo está escribiendo, un envío bloqueante traba las dos puntas. Los datos se acumulan en memoria y se confirman recién al entregarlos, con una ventana de 128 KiB. Esto ya causó un bloqueo intermitente: cuidado al tocarlo.

**gdbserver.** Escucha en todas las interfaces aunque se le pida `127.0.0.1`. En Linux se usa por stdio, con `ddb exec --listen`. En Windows no se encontró forma de hacer lo mismo, así que se limita con `--once`.

**Interfaz del agente.** `ui` solo mira y maneja `Apps` y `TrustStore`: no participa de la red ni del protocolo. Un hilo de trabajo lee el disco y detiene apps; el que dibuja usa una copia, así no se congela mientras una app tarda en cerrar. Los logs se limpian de secuencias de escape antes de mostrarlos, porque una app podría usarlas para controlar la terminal. Todo mensaje del agente sale por `report`: un `printf` suelto rompería la pantalla.

**Zig para compilar los agentes.** Un solo toolchain compila a los cinco destinos desde Linux, sin el SDK de Apple.

**xtool, descartado para macOS.** [xtool](https://github.com/xtool-org/xtool) genera apps de iOS, no de macOS. Podría servir si algún día se agrega iOS como destino.

**El lanzador no sabe de lenguajes ni de opciones.** Pasa los argumentos tal cual, y así una receta u opción nueva no obliga a publicarlo de nuevo. Solo mira `--image`, para bajarla, y `--help`. El texto de ayuda sí está repetido, porque tiene que verse sin Docker: `tests/launcher.py` avisa si le falta una opción.

**Cómo ejecuta `docker`.** Con los argumentos separados, sin shell, y buscándolo solo en las carpetas absolutas del `PATH`. En Windows, solo `docker.exe`: un `.cmd` pasaría por `cmd.exe`, que interpreta los argumentos de otra forma. Con Ctrl+C, el lanzador espera a que Docker termine y después borra el contenedor, al que le puso nombre: sin terminal, `docker compose run` corta pero lo deja andando (visto con Compose 5.8.1).

**Cuándo se reconstruye la imagen.** El lanzador guarda en `.ddb/image` el SHA-256 del `compose.yaml` con el que se construyó. Una fecha no alcanza: cambia al clonar o al cambiar de rama.

**Servidor MCP sin SDK.** Atiende la revisión 2026-07-28, que no tiene estado, y las anteriores, que empiezan con `initialize`. Son pocos mensajes y así sigue siendo un solo ejecutable. `build` usa `docker run` con la imagen del proyecto y no `docker compose run`, porque Compose montaría `ddb-home`, y con eso un asistente podría usar la otra PC. Corre en otro hilo para poder cancelarlo: hay que borrar el contenedor, no solo cortar `docker`.

**`ddb-home` es un volumen externo en el `compose.yaml` generado.** Lo comparten todos los proyectos, y así `docker compose down -v` no borra el emparejamiento.

## Agregar un lenguaje

Creá `container/recipes/<nombre>.sh` (solo minúsculas) y, si querés que se detecte solo, sumalo a `detect` en `container/ddb-dev`. La receta se carga con `source` y define funciones:

| Función | Obligatoria | Qué hace |
|---|---|---|
| `recipe_build` | sí | Deja todo lo necesario en `$OUT` y define `EXE` |
| `recipe_image` | para `init` | Suma a `APT` los paquetes y deja en `DOCKERFILE` el resto de las instrucciones para compilar para `$TARGET`; con `BREAK`, también el debugger |
| `recipe_logs` | no | Ajusta `ENVS` o `RUN_ARGS` para `debug` |
| `recipe_debug` | para `--break` | Copia el debugger a `$OUT/.ddb` y define cómo lanzarlo |
| `recipe_launch` | para `--break` | Imprime la configuración de VS Code en JSON |

`recipe_debug` puede definir `LAUNCH` directamente en lugar de usar `recipe_launch`.

Variables que recibe:

| | |
|---|---|
| `SRC`, `OUT`, `WORK` | proyecto, carpeta a enviar, carpeta de trabajo (`.ddb`) |
| `MODE`, `BREAK` | `run`, `debug` o `build`; `1` con `--break` |
| `TARGET`, `OS`, `ARCH` | por ejemplo `windows-x64`, `windows`, `x64` |
| `ID`, `PROJECT`, `EXE`, `APP_ARGS` | lo que indicó el usuario; `PROJECT` y `EXE` pueden venir vacíos |

Variables que puede definir:

| | |
|---|---|
| `EXE` | ejecutable, relativo a `$OUT` |
| `START_EXE` | qué lanzar en lugar de `EXE` (un debugger, por ejemplo) |
| `RUN_ARGS` | argumentos previos a los de la app |
| `ENVS` | `CLAVE=valor` |
| `FORWARDS` | puertos `LOCAL:REMOTO` |
| `EXEC`, `LISTEN` | servidor de debug por stdio y puerto local donde publicarlo |

`need <programa>...` corta con un mensaje claro si falta algo en el contenedor: usala al principio de `recipe_build`.

Ejemplo mínimo, para Go:

```bash
recipe_build() {
  local goos=$OS goarch=amd64
  [[ $OS != macos ]] || goos=darwin
  [[ $ARCH != arm64 ]] || goarch=arm64
  EXE=$ID; [[ $OS != windows ]] || EXE+=.exe
  (cd "$SRC" && CGO_ENABLED=0 GOOS=$goos GOARCH=$goarch go build -o "$OUT/$EXE" "${PROJECT:-.}")
}
```

Falta sumar Go a la imagen: este ejemplo no se probó.

## Agregar un comando

1. En `src/ddbd/main.cpp`, una rama en `handle_request`. Validá todo lo que llega con `is_valid_app_id` e `is_safe_relative`.
2. En `src/ddb/main.cpp`, una rama en `dispatch` y su línea en `kUsage`.
3. Un caso en `tests/e2e.sh` y, si recibe rutas o tamaños, otro en `tests/hostile.cpp`.
4. La tabla de comandos de `docs/USO.md` y la del protocolo en este archivo.

## Límites conocidos

- Los enlaces simbólicos a carpetas no se copian: un `.app` de macOS con frameworks no funciona.
- `log.txt` no tiene tope de tamaño. Se vacía en cada inicio.
- En Windows, `stop` cierra la app sin avisarle.
- La interfaz no muestra como corriendo lo que se lanza con `exec`, que usa `--break` en .NET y, en Linux, también en C++ y Rust.
- Si el agente muere de golpe en Linux o macOS, las apps que lanzó siguen abiertas.
- `ddbd revoke` no corta las conexiones que ya están abiertas.
- `--break` en Windows con C++ o Rust deja `gdbserver` expuesto en la red hasta que se conecta el debugger.
- Solo IPv4.
- En C++ para Windows, una DLL propia puede necesitar `libstdc++-6.dll` y `libgcc_s_seh-1.dll`, que la receta no copia.
- `netcoredbg` se descarga sin verificar un hash.
- Con Docker Desktop en Linux, `ninja` a veces avisa `premature end of file` en la carpeta compartida y recompila todo, también sin `ddb-dev`. Una vez `ninja` se cayó; en una carpeta nueva no volvió a pasar.
- El contenedor corre como root: en un host Linux, `.ddb/` queda a nombre de root.

## Pendientes

En orden sugerido:

1. Probar en un Windows real, primero con C++ o Node y después con .NET (WPF y WinForms).
2. Definir si Ctrl+C en `ddb-dev debug` también debe cerrar la app remota. Hoy no la cierra.
3. Sumar al servidor MCP `propose` y `apply`, cuando exista `ddb.json`.
4. Probar el agente en macOS.
5. Probar Electron, y Rust, Python y .NET contra Windows.
6. Probar `--break` desde VS Code.
7. Número de versión en el protocolo.
