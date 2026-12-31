# ddb: Desktop Debug Bridge

**English** | [Español](README.es.md)

Like `adb` over Wi-Fi, but for desktop apps on Windows, macOS and Linux: you build in a Linux container, the app runs on another PC, and its logs show up in your console.

| Piece | Runs on | What it does |
|---|---|---|
| `ddb-dev` | your machine and container | On your machine, a single executable that starts the project's container and repeats the command there. Inside, it detects the language, builds for the other PC's system, and runs or debugs the app there |
| `ddb` | container | Pairs devices, copies only what changed, starts and stops apps, and shows logs |
| `ddbd` | test PC | Agent. Knows nothing about languages: it receives files, launches an executable and returns its output |

Languages: .NET, C++, Rust, Python, Node and Electron.

## Quick start

```bash
# 1. Development image, and agents for each system (written to dist/)
docker build -t ddb-dev -f container/Dockerfile .
docker build --target agents -o dist -f container/Dockerfile .   # or download them from Releases

# 2. On the test PC, as your regular user
ddbd                  # opens the agent; press p to get an address and a code

# 3. Container with your project
docker run -it --rm -v ddb-home:/ddb-home -v "$PWD/my-app:/work/my-app" -w /work/my-app ddb-dev

# 4. Inside the container
ddb pair 192.168.1.50:51234      # the address shown by the agent; only once
ddb-dev debug                    # builds, installs, starts and streams the logs
```

There is also a [slim image](docs/USO.md#instalación), `ghcr.io/eastanganelli/ddb`, with no compilers, so you can add only what your project uses.

With `ddb-dev` installed on your machine (Windows, Linux or macOS) you never need to open the container: `ddb-dev init` writes a minimal `compose.yaml` for your project, and `ddb-dev run` or `debug` do the rest. See [the guide](docs/USO.md#generar-el-contenedor-del-proyecto).

## With Claude

In Claude Code, to let it inspect and build your project and see the compiler errors:

```
/plugin install ddb-dev --marketplace eastanganelli/ddb
```

For Claude Desktop and other MCP clients, see [the guide](docs/USO.md#usarlo-con-claude-mcp).

## Documentation

The guides and the messages printed by the tools are in Spanish.

- [User guide](docs/USO.md): installation, pairing, debugging, commands and troubleshooting.
- [Developer guide](docs/DESARROLLO.md): architecture, protocol, recipes, tests and known limits.

## Status

Version 0.1, experimental. The core passes its tests on Linux. On real Windows and macOS machines, only agent startup has been verified; on Windows it was also tested with Wine. See [what has been tested](docs/DESARROLLO.md#qué-está-probado) for details.

## Security

`ddbd` runs whatever an authorized computer sends it. Use it on trusted networks, and read [Security](docs/USO.md#seguridad) before leaving it running permanently.

## License

[MIT](LICENSE). Third-party code keeps its own license: see [THIRD_PARTY.md](THIRD_PARTY.md).
