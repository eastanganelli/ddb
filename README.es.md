# ddb: Desktop Debug Bridge

[English](README.md) | **Español**

Como `adb` por Wi-Fi, pero para apps de escritorio en Windows, macOS y Linux: compilás en un contenedor Linux, la app corre en otra PC y sus logs aparecen en tu consola.

| Pieza | Dónde corre | Qué hace |
|---|---|---|
| `ddb-dev` | tu máquina y contenedor | En tu máquina, un ejecutable que levanta el contenedor del proyecto y repite ahí el comando. Adentro, detecta el lenguaje, compila para el sistema de la otra PC y ejecuta o debuggea la app |
| `ddb` | contenedor | Empareja equipos, copia solo lo que cambió, inicia, detiene y muestra logs |
| `ddbd` | PC de prueba | Agente. No sabe de lenguajes: recibe archivos, lanza un ejecutable y devuelve su salida |

Lenguajes: .NET, C++, Rust, Python, Node y Electron.

## Inicio rápido

```bash
# 1. Imagen de desarrollo y agentes para cada sistema (quedan en dist/)
docker build -t ddb-dev -f container/Dockerfile .
docker build --target agents -o dist -f container/Dockerfile .   # o bajalos de Releases

# 2. En la PC de prueba, con tu usuario normal
ddbd                  # abre el agente; con p muestra una dirección y un código

# 3. Contenedor con tu proyecto
docker run -it --rm -v ddb-home:/ddb-home -v "$PWD/mi-app:/work/mi-app" -w /work/mi-app ddb-dev

# 4. Adentro del contenedor
ddb pair 192.168.1.50:51234      # la dirección que mostró el agente; una sola vez
ddb-dev debug                    # compila, instala, inicia y muestra los logs en vivo
```

Hay también una [imagen liviana](docs/USO.md#instalación), `ghcr.io/eastanganelli/ddb`, sin compiladores, para sumarle solo lo que use tu proyecto.

Con `ddb-dev` instalado en tu máquina (Windows, Linux o macOS) no hace falta abrir el contenedor: `ddb-dev init` escribe un `compose.yaml` mínimo para tu proyecto, y `ddb-dev run` o `debug` hacen el resto. Ver [la guía](docs/USO.md#generar-el-contenedor-del-proyecto).

## Con Claude

En Claude Code, para que mire y compile tu proyecto y vea los errores:

```
/plugin install ddb-dev --marketplace eastanganelli/ddb
```

Para Claude Desktop y otros clientes MCP, ver [la guía](docs/USO.md#usarlo-con-claude-mcp).

## Documentación

- [Guía de uso](docs/USO.md): instalación, emparejamiento, debug, comandos y problemas frecuentes.
- [Guía de desarrollo](docs/DESARROLLO.md): arquitectura, protocolo, recetas, pruebas y límites conocidos.

## Estado

Versión 0.1, experimental. El núcleo pasa sus pruebas en Linux. En Windows y macOS reales solo se comprobó que el agente arranca; en Windows se probó además con Wine. El detalle está en [qué está probado](docs/DESARROLLO.md#qué-está-probado).

## Seguridad

`ddbd` ejecuta lo que le mande un equipo autorizado. Usalo en redes de confianza y leé [Seguridad](docs/USO.md#seguridad) antes de dejarlo permanente.

## Licencia

[MIT](LICENSE). El código de terceros conserva su licencia: ver [THIRD_PARTY.md](THIRD_PARTY.md).
