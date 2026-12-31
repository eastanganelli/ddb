# Código de terceros

La licencia MIT de este repositorio no cubre lo que está en `third_party/`, que conserva la suya.

| Componente | Versión | Licencia | Cambios |
|---|---|---|---|
| [mbedTLS](https://github.com/Mbed-TLS/mbedtls) | 3.6.8 | Apache-2.0 o GPL-2.0-or-later, a elección (`third_party/mbedtls/LICENSE`) | Solo `library/` e `include/`, sin modificar. Se configura desde `src/common/mbedtls_user_config.h` |
| [FTXUI](https://github.com/ArthurSonzogni/FTXUI) | 7.0.3 | MIT (`third_party/ftxui/LICENSE`) | Solo `src/` e `include/`, sin las pruebas y sin modificar. Lo usa `ddbd` para su interfaz de consola |
| [nlohmann/json](https://github.com/nlohmann/json) | 3.12.0 | MIT (`third_party/nlohmann/LICENSE`) | Solo `json.hpp`, sin modificar. Lo usa `ddb-dev` para el servidor MCP |
| [mdns](https://github.com/mjansson/mdns) | copia de `mdns.h` | Dominio público (`third_party/mdns/LICENSE`) | `<Winsock2.h>` y `<Ws2tcpip.h>` en minúsculas, para compilar desde Linux |

Los binarios que genera `build-all.sh` enlazan además las bibliotecas de C y C++ que trae Zig 0.17.1: libc++, libc++abi y libunwind (Apache-2.0 con excepción de LLVM), musl en Linux (MIT) y MinGW-w64 en Windows, además del soporte del propio Zig (MIT). Sus licencias están en `third_party/licenses/`; el release de `ddb-dev` incluye las que correspondan. Si vas a distribuir los otros binarios, revisalas.

La imagen del contenedor instala herramientas con licencias propias (GDB y gdbserver, netcoredbg, .NET SDK, Node, Rust, uv). No forman parte de este repositorio. Con `ddb-dev debug --break`, el debugger se copia a la PC de prueba junto con la app: no lo incluyas en lo que distribuyas.
