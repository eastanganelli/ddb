# Guía de uso

- [Requisitos](#requisitos)
- [Instalación](#instalación)
- [Generar el contenedor del proyecto](#generar-el-contenedor-del-proyecto)
- [Emparejar](#emparejar)
- [Ejecutar y debuggear](#ejecutar-y-debuggear)
- [Usarlo con Claude (MCP)](#usarlo-con-claude-mcp)
- [Lenguajes y destinos](#lenguajes-y-destinos)
- [Referencia de comandos](#referencia-de-comandos)
- [Dónde queda cada cosa](#dónde-queda-cada-cosa)
- [Seguridad](#seguridad)
- [Problemas frecuentes](#problemas-frecuentes)

## Requisitos

- **Computadora de desarrollo:** Docker con Compose 2.17 o posterior, en cualquier sistema.
- **PC de prueba:** Windows x64, Linux (x64 o arm64) o macOS 13 o posterior. No necesita .NET, Python ni Node: viajan con la app.
- Las dos en la misma red privada, o conectadas por una VPN como Tailscale. Pueden ser la misma máquina.

## Instalación

**Imagen del contenedor**

```bash
docker build -t ddb-dev -f container/Dockerfile .
```

La primera vez tarda, porque baja todos los toolchains y compila los agentes.

**Imagen liviana**

`ghcr.io/eastanganelli/ddb` trae solo `ddb`, `ddb-dev` y las recetas, sin compiladores. Sumale lo que use tu proyecto. Por ejemplo, para C++:

```dockerfile
FROM ghcr.io/eastanganelli/ddb:latest
RUN apt-get update && apt-get install -y --no-install-recommends \
      g++ cmake ninja-build g++-mingw-w64-x86-64-posix
```

| Lenguaje | Qué necesita |
|---|---|
| C++ | `cmake`, `ninja-build` y `g++` (Linux x64), `g++-mingw-w64-x86-64-posix` (Windows) o Zig (macOS y Linux arm64) |
| Rust | `cargo` con el target de destino, y `g++` o `g++-mingw-w64-x86-64-posix`; para macOS y Linux arm64, `cargo-zigbuild` y Zig |
| .NET | SDK de .NET y `libicu74` |
| Python | `uv` |
| Node | Node con `npm` |
| Electron | lo de Node y `@electron/packager` |

`--break` pide además el debugger: `gdb` y `gdbserver` en C++ y Rust (para Windows, `gdb-mingw-w64` y `gdb-mingw-w64-target`), o `netcoredbg` en `/opt/ddb/netcoredbg/<destino>` para .NET. Las versiones que usa la imagen completa están en `container/Dockerfile`.

**Agentes**

Si hay un release publicado, bajá el de tu sistema desde [Releases](https://github.com/eastanganelli/ddb/releases). Para compilarlos vos:

```bash
docker build --target agents -o dist -f container/Dockerfile .
```

Copiá a la PC de prueba el `ddbd` de su carpeta: `dist/windows-x64`, `linux-x64`, `linux-arm64`, `macos-arm64` o `macos-x64`. No lleva instalador.

Ejecutalo con tu usuario normal, desde una terminal, y dejala abierta:

```
ddbd
```

Se abre la [interfaz del agente](#interfaz-del-agente). Al cerrarla se cierran también las apps que haya iniciado.

Para que arranque solo al entrar a tu sesión: `ddbd autostart on` (y `off` para quitarlo).

**Abrir el contenedor**

```bash
docker run -it --rm -v ddb-home:/ddb-home -v "$PWD/mi-app:/work/mi-app" -w /work/mi-app ddb-dev
```

- El volumen `ddb-home` guarda el emparejamiento. Sin él, tenés que emparejar cada vez.
- El nombre de la carpeta es el nombre de la app en la otra PC. Si montás dos proyectos en una carpeta con el mismo nombre, se pisan: en ese caso usá `--id`.
- En un host Linux podés sumar `--network host` para que `ddb` encuentre los equipos solo.

## Generar el contenedor del proyecto

`ddb-dev init` detecta el lenguaje y crea un `compose.yaml` con la imagen liviana más lo necesario para compilarlo. Después, `ddb-dev` levanta el contenedor por vos: no hace falta abrir una consola adentro.

`ddb-dev` es un solo ejecutable, sin instalador, para Windows, Linux y macOS. Bajá el de tu sistema desde [Releases](https://github.com/eastanganelli/ddb/releases) (los que empiezan con `ddb-dev`), o compilalo con los [agentes](#instalación), y dejalo en una carpeta del `PATH`:

| Sistema | Dónde |
|---|---|
| Linux y macOS | `~/.local/bin/ddb-dev` |
| Windows | por ejemplo `%LOCALAPPDATA%\Programs\ddb-dev\ddb-dev.exe`; sumá esa carpeta al `PATH` de tu usuario |

El binario no está firmado. En macOS, si lo bajaste con el navegador: `xattr -d com.apple.quarantine ~/.local/bin/ddb-dev`. En Windows, SmartScreen puede avisar la primera vez. Si tenías el script `ddb-dev` de una versión anterior, reemplazalo: ya no funciona fuera del contenedor.

En la carpeta del proyecto:

```bash
ddb-dev init                              # pregunta el sistema de la otra PC
ddb-dev ddb pair 192.168.1.50:51234       # solo la primera vez
ddb-dev debug                             # o run, que compila en Release, o build
ddb-dev shell                             # una terminal adentro, si la necesitás
```

- Cada comando corre en un contenedor nuevo, que se borra al terminar. El emparejamiento y los paquetes descargados quedan en volúmenes.
- Si cambia el contenido de `compose.yaml`, la imagen se reconstruye en el siguiente comando.
- Los argumentos llegan intactos a la app, también con espacios, acentos y `--`. En PowerShell 5, las comillas dobles dentro de un argumento las altera el propio PowerShell.
- `ddb-dev` devuelve el código de salida del comando que ejecutó.
- Para usar breakpoints, creá el archivo con `ddb-dev init --break`: suma el debugger.
- La imagen queda preparada para un solo destino. Para otro: `ddb-dev init --target linux-x64 --force`.
- `init` no detecta bibliotecas del sistema: si tu proyecto usa, por ejemplo, OpenCV, agregala a mano en `compose.yaml`.
- Sin `ddb-dev` instalado, usá Docker Compose directamente: `docker volume create ddb-home` una vez, y `docker compose run --rm dev ddb-dev debug`.

| Opción de `init` | Para qué |
|---|---|
| `--target T` | Sistema de la otra PC. Sin terminal es obligatoria |
| `--lang L`, `--id NOMBRE` | Igual que en `run` y `debug` |
| `--break` | Sumar el debugger |
| `--image I` | Otra imagen liviana de base |
| `--force` | Reemplazar el `compose.yaml` que haya |
| `--stdout` | Mostrarlo sin guardarlo |

## Emparejar

Se hace una vez por equipo.

1. En la interfaz de `ddbd`, apretá `p`. O, con `ddbd` corriendo, ejecutá `ddbd pair` en otra terminal. Muestra una dirección y un código de 6 dígitos que vence a los 2 minutos.
2. En el contenedor:

```bash
ddb pair 192.168.1.50:51234
ddb devices
```

El puerto para emparejar cambia cada vez y solo sirve para emparejar.

| Situación | Qué hacer |
|---|---|
| Docker Desktop y PC de prueba son la misma máquina | `ddb pair host.docker.internal:PUERTO` |
| Host Linux con `--network host` | `ddb pair`, sin dirección: lo encuentra solo |
| El equipo cambió de IP | `ddb connect <equipo> <IP>` |
| Dos equipos con el mismo nombre | `-s` con los primeros caracteres de la huella (mínimo 6), que están en `/ddb-home/devices` |

## Ejecutar y debuggear

```bash
ddb-dev run      # compila en Release, instala lo que cambió, inicia y muestra el log
ddb-dev debug    # compila en Debug y muestra logs en vivo y completos
```

Los argumentos de la app van después de `--`:

```bash
ddb-dev debug -- --archivo "mis datos.csv"
```

Ctrl+C corta el log, pero **la app sigue abierta** en la otra PC. Para cerrarla: `ddb stop <app>`. Volver a correr `run` o `debug` la reinicia.

### Qué agrega `debug` a los logs

| | |
|---|---|
| C/C++ | `printf` y `std::cout` salen al instante, sin `flush`, y no se pierden si la app se cae |
| .NET | `Debug.WriteLine` y `Trace.WriteLine`, y número de línea en las excepciones |
| Rust | backtrace en los panics y `RUST_LOG=debug` |
| Python | traceback también en caídas nativas (`faulthandler`) |
| Node | `--enable-source-maps` y `--trace-uncaught` |
| Electron | los `console.log` de las ventanas |

En Windows el agente captura además `OutputDebugString`, tanto en `run` como en `debug`.

Cuando la app termina, `ddb` traduce los códigos de caída más comunes:

```
[mi-app termino con codigo 0xC0000005: acceso a memoria invalido]
```

Si tu programa C++ llama a `std::ios::sync_with_stdio(false)`, `cout` vuelve a tener su propio buffer: ahí sí necesitás `std::flush` o `std::endl`.

### Breakpoints

```bash
ddb-dev debug --break
```

La app queda **esperando** a que conectes un debugger, así que puede parecer colgada.

1. Abrí el proyecto en VS Code dentro del contenedor (Dev Containers), con la extensión del lenguaje.
2. Copiá `.ddb/launch.json` a `.vscode/launch.json`.
3. Corré el comando y esperá a que diga que la app inició o que está escuchando.
4. Poné un breakpoint y apretá F5.

Los puertos escuchan en el `127.0.0.1` del contenedor: un editor abierto fuera de él no los ve.

En C++ y Rust también podés usar GDB desde la terminal, con el comando que muestra `ddb-dev`.

## Usarlo con Claude (MCP)

`ddb-dev` incluye un servidor MCP local, para que Claude u otro asistente mire el proyecto, lo compile y vea los errores del compilador. Es opcional: todo lo demás funciona sin IA.

Antes, en la carpeta del proyecto, creá el `compose.yaml` con `ddb-dev init` y corré `ddb-dev build` una vez: la primera construye la imagen y puede tardar más de lo que espera el asistente.

**Claude Code.** Con el link del repositorio alcanza: el plugin baja solo el ejecutable del release. Adentro de Claude Code:

```
/plugin install ddb-dev --marketplace eastanganelli/ddb
```

En versiones anteriores a la 2.1.275 son dos pasos: `/plugin marketplace add eastanganelli/ddb` y `/plugin install ddb-dev@ddb`. Usa la carpeta donde abriste Claude Code; con `/mcp` ves si quedó conectado.

**Claude Desktop.** No acepta el link del repositorio. Bajá `ddb-dev-X.Y.Z-claude-desktop.mcpb` desde [Releases](https://github.com/eastanganelli/ddb/releases), abrilo con Claude Desktop y elegí la carpeta del proyecto.

**Sin plugin, o con otro cliente.** Si ya tenés `ddb-dev` en el `PATH`, el servidor es `ddb-dev mcp [carpeta]`, por stdio. En Claude Code, desde la carpeta del proyecto:

```bash
claude mcp add ddb-dev -- ddb-dev mcp
```

| Herramienta | Qué hace |
|---|---|
| `inspect` | Lista los archivos, muestra los que dicen cómo se compila y avisa si falta `compose.yaml` |
| `build` | Compila en Release, en el contenedor, y devuelve la salida del compilador |

- Solo accede a la carpeta del proyecto, y no sigue enlaces simbólicos.
- No puede emparejar equipos ni ejecutar nada en la otra PC. `build` no monta `ddb-home` ni los otros volúmenes, variables o permisos que tenga tu `compose.yaml`.
- No devuelve los `.env` ni archivos de claves, y tapa sus valores y las credenciales de formato conocido si aparecen en otro lado. No es infalible: no dejes credenciales en el código.
- Compilar ejecuta los scripts de compilación del proyecto, adentro del contenedor y con acceso a la red. Usalo con proyectos en los que confíes.

## Lenguajes y destinos

| | Se detecta por | Qué viaja a la otra PC | Debugger de `--break` | Puerto |
|---|---|---|---|---|
| .NET | `*.csproj`, `*.sln` | publicación autocontenida | netcoredbg | 4711 |
| C++ | `CMakeLists.txt` | binario | gdbserver | 2345 |
| Rust | `Cargo.toml` | binario | gdbserver | 2345 |
| Python | `*.py`, `requirements.txt`, `pyproject.toml` | intérprete, dependencias y código | debugpy | 5678 |
| Node | `package.json` | `node`, dependencias y código | inspector | 9229 |
| Electron | `electron` en `package.json` | app empaquetada | inspector y DevTools | 9229 y 9222 |

| Destino | `run` y `debug` | `debug --break` |
|---|---|---|
| windows-x64 | todos | todos |
| linux-x64 | todos | todos |
| linux-arm64 | todos | .NET, Python, Node, Electron |
| macos-arm64, macos-x64 | todos menos Electron | Python y Node |

Esto es lo que las recetas contemplan, no lo que ya se verificó: mirá [qué está probado](DESARROLLO.md#qué-está-probado).

- **C++ y Rust en Windows** se compilan con MinGW, no con MSVC. Una biblioteca que solo exista para MSVC no va a enlazar.
- **C++ y Rust en Linux x64** necesitan en destino una glibc igual o más nueva que la de Ubuntu 24.04 (2.39).
- **macOS:** C++ y Rust sirven mientras no usen frameworks de Apple, que requieren su SDK.
- **Python** usa 3.13. Para otra versión: `PYTHON_TARGET_VERSION=3.12 ddb-dev run`. Las dependencias tienen que publicar wheels para el destino.
- **Python, Node y Electron** copian toda la carpeta del proyecto, salvo `.git`, dependencias y entornos virtuales. Eso incluye archivos como `.env`: si tienen credenciales, van a quedar en la otra PC.
- **Node** usa la 24. Para otra: `NODE_TARGET_VERSION=22 ddb-dev run`. Los módulos nativos tienen que publicar binarios para el destino.

## Referencia de comandos

### `ddb-dev <run|debug|build> [carpeta] [opciones] [-- argumentos]`

`init`, `shell` y `ddb` están en [Generar el contenedor del proyecto](#generar-el-contenedor-del-proyecto).

| Opción | Para qué |
|---|---|
| `--break` | Con `debug`: esperar a un debugger |
| `--env K=V` | Variable de entorno para la app. Se puede repetir |
| `--lang L` | Forzar el lenguaje: `dotnet`, `cpp`, `rust`, `python`, `node`, `electron` |
| `--id NOMBRE` | Nombre de la app en la otra PC |
| `--project F` | Qué `.csproj`, binario de Cargo o script usar, si hay varios |
| `--exe NOMBRE` | Qué ejecutable iniciar, si se generan varios |
| `--target T` | Compilar para otro destino. Con `build` no hace falta tener un equipo emparejado |
| `-s EQUIPO` | Qué equipo usar, si hay varios |

`build` solo compila y deja el resultado en `.ddb/out/<destino>`.

### `ddb`

| Comando | Qué hace |
|---|---|
| `devices` | Equipos emparejados y visibles |
| `pair [IP:PUERTO] [código]` | Empareja |
| `connect <equipo> <IP[:PUERTO]>` | Actualiza la dirección |
| `info` | Sistema, arquitectura y nombre del equipo |
| `forget <equipo>` | Lo olvida de este lado |
| `install <carpeta> --id <app> [--exe <ruta>]` | Copia lo que cambió y borra lo que ya no está |
| `push <archivo o carpeta> <app>[/subcarpeta]` | Agrega archivos sin borrar nada |
| `apps` | Apps instaladas y su estado |
| `start <app> [--exe <ruta>] [--env K=V] [-- args]` | Inicia, o reinicia si ya corría |
| `logs <app> [-f]` | Log de la última ejecución; `-f` lo sigue en vivo |
| `stop <app>` / `uninstall <app>` | Cierra / cierra y borra |
| `path <app>` | Carpeta de la app en la otra PC |
| `run <carpeta> --id <app> [...]` | `install`, `start` y `logs -f` en un paso |
| `forward <local>[:<remoto>]` | Lleva un puerto del contenedor al `127.0.0.1` de la otra PC |
| `exec <app> [--listen PUERTO] -- <programa> [args]` | Ejecuta con stdin y stdout conectados |

Con varios equipos emparejados, elegí uno con `-s <nombre>` o con la variable `DDB_DEVICE`.

`ddb` sirve sin `ddb-dev` para cualquier carpeta que ya tenga un ejecutable:

```bash
ddb run ./salida --id mi-app --exe MiApp.exe -- --verbose
```

`install` nunca borra archivos que haya creado la propia app, como configuraciones o bases de datos. `uninstall` sí borra todo.

### `ddbd`

| Comando | Qué hace |
|---|---|
| `ddbd` | Inicia el agente, con interfaz si hay una terminal |
| `ddbd pair` | Muestra un código para emparejar |
| `ddbd peers` | Computadoras autorizadas |
| `ddbd revoke <nombre>` | Les quita el acceso, con efecto inmediato para conexiones nuevas |
| `ddbd autostart on\|off` | Inicio automático con la sesión |

Opciones: `--port N` (por defecto 47800), `--no-mdns`, `--no-ui`, `--allow-public`, `--allow-admin`.

### Interfaz del agente

| Tecla | Qué hace |
|---|---|
| `Tab`, `←` `→` o `1` `2` `3` | Cambia de pestaña: Apps, Computadoras, Actividad |
| `↑` `↓` | Elige una app o una computadora |
| `p` | Muestra un código para emparejar |
| `d` | Detiene la app elegida |
| `x` | Desinstala la app, o le quita el acceso a la computadora. Pide confirmación |
| `q` | Sale. Si hay apps corriendo, pide confirmación |
| `Ctrl+C` | Sale sin preguntar |

También funciona con el mouse. La pestaña Apps muestra en vivo el final del log de la app elegida.

Desde ahí no se inician apps: los argumentos y las variables que necesitan los manda `ddb-dev`.

Sin terminal (doble clic en Linux, inicio automático en Linux y macOS, salida a un archivo) o con `--no-ui`, el agente funciona igual y solo escribe mensajes simples.

## Dónde queda cada cosa

| | |
|---|---|
| Datos del agente en Windows | `%LOCALAPPDATA%\ddb` |
| Datos del agente en Linux y macOS | `~/.ddb` |
| Datos de `ddb` en el contenedor | `/ddb-home` |
| App instalada | `apps/<app>/files` dentro de los datos del agente |
| Log de la última ejecución | `apps/<app>/log.txt` |
| Compilación | `.ddb/` dentro de tu proyecto; se ignora sola en Git |

La variable `DDB_HOME` cambia la carpeta de datos.

## Seguridad

Una computadora autorizada puede ejecutar cualquier cosa con tu usuario en la PC de prueba. Tratá el emparejamiento como una llave de tu sesión.

- El código de emparejamiento nunca viaja por la red, vence a los 2 minutos y admite 3 intentos.
- Después, todo va cifrado y cada lado verifica la identidad del otro.
- El agente solo acepta conexiones desde redes privadas y se niega a correr como administrador o root. Evitá `--allow-public` y `--allow-admin`.
- No arranca solo, salvo que uses `autostart on`.
- El volumen `ddb-home` contiene una clave privada: no lo compartas ni lo subas a un repositorio.
- Si perdés una computadora autorizada, ejecutá `ddbd revoke <nombre>` en cada PC de prueba.
- **C++ y Rust en Windows con `--break`:** `gdbserver` escucha en todas las interfaces, sin contraseña, hasta que se conecta el debugger. Si el Firewall pregunta por él, elegí **Cancelar**: `ddb` entra por loopback y no necesita ese permiso.

## Problemas frecuentes

| Qué ves | Qué pasa |
|---|---|
| `falta docker` | `docker` no está en el `PATH`. `ddb-dev` no lo busca en la carpeta actual |
| `docker esta instalado pero no responde` | Docker Desktop o el servicio no están iniciados, o tu usuario no tiene permiso |
| `Docker Compose X es viejo` | Actualizá a la 2.17 o posterior |
| `no se pudo bajar la imagen` | No existe, es privada o no hay red. Con `init --image` podés usar otra |
| El Firewall de Windows pregunta por `ddbd` | Permitilo solo en redes privadas |
| SmartScreen o el antivirus avisan por `ddbd.exe` | El binario no está firmado y su función se parece a la de un control remoto. Si no confiás en el que tenés, compilalo vos |
| `no responde IP:PUERTO` | `ddbd` no está corriendo, el Firewall lo bloquea o cambió la IP |
| `rechazo la conexion: volve a emparejar` | El equipo te revocó o perdió sus datos. Repetí el emparejamiento |
| `ddb pair` no encuentra nada | Docker Desktop no deja pasar mDNS. Usá la dirección que muestra `ddbd pair` |
| `rechazada: ... (IP publica)` en el agente | Tu red usa direcciones fuera de los rangos privados. Usá una VPN; `--allow-public` es el último recurso |
| `codigo incorrecto o vencido` | Generá otro con `ddbd pair` |
| La app inicia pero no se ve la ventana | `ddbd` tiene que correr dentro de tu sesión gráfica, no como servicio ni por SSH |
| No llega `Debug.WriteLine` en Windows | Cerrá DebugView y reiniciá `ddbd`: solo un programa a la vez puede capturarlo |
| `falta una DLL` | La app usa una biblioteca que no quedó junto al `.exe` |
| `hay varios ejecutables` o `genero N ejecutables` | Indicá cuál con `--exe` |
