// ddb-dev: corre en la maquina de desarrollo y ejecuta cada tarea en el contenedor del proyecto.
// Es solo el lanzador: detectar el lenguaje y compilar es cosa de container/ddb-dev, adentro.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>

#include "command.h"

using Args = std::vector<std::string>;

static const char* kImage = "ghcr.io/eastanganelli/ddb:latest";
static const char* kUsage =
    "ddb-dev - compila en un contenedor y ejecuta o debuggea la app en otra PC\n\n"
    "Usalo en la carpeta del proyecto. Necesita Docker con Compose 2.17 o posterior.\n\n"
    "  ddb-dev init [opciones]              crea un compose.yaml con lo minimo para compilar el proyecto\n"
    "  ddb-dev run [opciones] [-- args]     compila en Release, instala lo que cambio, inicia y muestra el log\n"
    "  ddb-dev debug [opciones] [-- args]   igual, en modo Debug y con los logs completos\n"
    "  ddb-dev build [opciones]             solo compila, en .ddb/out\n"
    "  ddb-dev shell                        abre una terminal en el contenedor\n"
    "  ddb-dev ddb <...>                    ejecuta ddb en el contenedor; por ejemplo:\n"
    "                                       ddb-dev ddb pair 192.168.1.50:51234\n"
    "  ddb-dev --help | --version\n\n"
    "Con run, debug y build:\n"
    "  --break        (con debug) la app espera a que conectes un debugger, para usar breakpoints\n"
    "  --env K=V      variable de entorno para la app (se puede repetir)\n"
    "  --project F    .csproj, binario de Cargo o script principal, si hay varios\n"
    "  --exe NOMBRE   ejecutable a iniciar, si la compilacion genera varios\n"
    "  -s EQUIPO      equipo, si hay varios emparejados\n\n"
    "Tambien con init:\n"
    "  --lang L       dotnet | cpp | rust | python | node | electron (por defecto, se detecta)\n"
    "  --id NOMBRE    nombre de la app en el equipo (por defecto, el de la carpeta)\n"
    "  --target T     windows-x64 | linux-x64 | linux-arm64 | macos-x64 | macos-arm64\n\n"
    "Solo con init:\n"
    "  --break        suma el debugger a la imagen\n"
    "  --image I      imagen liviana de base (por defecto, ghcr.io/eastanganelli/ddb:latest)\n"
    "  --force        reemplaza el compose.yaml que haya\n"
    "  --stdout       lo muestra en vez de guardarlo\n";

struct Interrupted {};

// Entre un comando y otro, un Ctrl+C tiene que cortar todo.
static void check_interrupt() {
    if (interrupted()) throw Interrupted{};
}

// La carpeta del proyecto, como la ve el usuario: si entro por un enlace simbolico, con ese nombre.
static fs::path project_dir() {
    fs::path cwd = fs::current_path();
#ifndef _WIN32
    std::error_code ec;
    if (const char* p = std::getenv("PWD"); p && *p == '/' && fs::equivalent(p, cwd, ec) && !ec) return fs::path(p).lexically_normal();
#endif
    return cwd;
}

// Lo mismo que app_id en container/ddb-dev, byte por byte.
static std::string app_id(const fs::path& dir) {
    std::string s = to_utf8(dir.filename());
    auto alnum = [](unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    for (char& c : s)
        if (!alnum((unsigned char)c) && c != '.' && c != '_' && c != '-') c = '-';
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), alnum));
    while (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

static std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

static fs::path find_docker() {
    fs::path docker = find_program("docker");
    if (docker.empty()) throw Error("falta docker: instala Docker Desktop, o Docker Engine con Compose, y revisa que este en el PATH");
    return docker;
}

static void require_daemon(const fs::path& docker) {
    std::string out;
    int rc = capture(docker, {"version", "--format", "{{.Server.Version}}"}, out);
    check_interrupt();
    if (rc != 0) throw Error("docker esta instalado pero no responde: ¿esta iniciado?\n" + trim(out));
}

static void require_compose(const fs::path& docker) {
    std::string out;
    int rc = capture(docker, {"compose", "version", "--short"}, out);
    check_interrupt();
    if (rc != 0) throw Error("falta Docker Compose: ddb-dev necesita la version 2.17 o posterior");
    for (auto& line : split(out, '\n')) {  // docker puede escribir advertencias antes
        int major = 0, minor = 0;
        if (sscanf(line.c_str() + (line[0] == 'v'), "%d.%d", &major, &minor) != 2) continue;
        if (major > 2 || (major == 2 && minor >= 17)) return;
        throw Error("Docker Compose " + trim(line) + " es viejo: ddb-dev necesita la version 2.17 o posterior");
    }
    throw Error("no se entiende la version de Docker Compose: " + trim(out));
}

static bool has_help(const Args& v) {
    for (auto& a : v) {
        if (a == "--") return false;
        if (a == "-h" || a == "--help") return true;
    }
    return false;
}

// Un campo de --mount es CSV: asi entran rutas con comas, comillas o dos puntos.
static std::string bind_mount(const std::string& source, const std::string& target) {
    std::string quoted;
    for (char c : source) quoted += c == '"' ? "\"\"" : std::string(1, c);
    return "type=bind,\"source=" + quoted + "\",target=" + target;
}

static std::string container_name() {
    std::random_device rd;
    char name[32];
    snprintf(name, sizeof name, "ddb-dev-%08x%08x", (unsigned)rd(), (unsigned)rd());
    return name;
}

// Sin terminal, "docker compose run" corta con Ctrl+C pero deja el contenedor andando: por eso va con nombre.
static int run_container(const fs::path& docker, const std::string& name, const Args& a) {
    check_interrupt();
    int rc = run(docker, a);
    if (interrupted()) {
        std::string ignored;
        capture(docker, {"rm", "-f", name}, ignored);
    }
    return rc;
}

static int init(const Args& v) {
    std::string image = kImage;
    for (size_t i = 1; i + 1 < v.size() && v[i] != "--"; ++i)
        if (v[i] == "--image") image = v[++i];
    // Va suelta en la linea de docker: que no se pueda confundir con una opcion.
    if (image.empty() || !isalnum((unsigned char)image[0])) throw Error("--image invalida: " + image);

    const fs::path dir = project_dir();
    const std::string name = app_id(dir);
    if (name.empty()) throw Error("el nombre de la carpeta no sirve como nombre de app: renombrala");
    const fs::path docker = find_docker();
    require_daemon(docker);

    std::string ignored;
    if (capture(docker, {"image", "inspect", image}, ignored) != 0) {
        check_interrupt();
        // A stderr, para que "init --stdout" entregue solo el YAML.
        int rc = run(docker, {"pull", image}, Output::ToStderr);
        check_interrupt();
        if (rc != 0) throw Error("no se pudo bajar la imagen " + image + ": no existe, es privada o no hay red");
    }
    check_interrupt();

    // --init: sin eso, Ctrl+C no corta lo que corre como proceso 1.
    const std::string container = container_name();
    Args a{"run", "--rm", "--name", container, "--init", "-i"};
    if (interactive_console()) a.push_back("-t");
    std::string source = to_utf8(dir);
#ifdef _WIN32
    std::replace(source.begin(), source.end(), '/', '\\');  // to_utf8 las da vuelta
#endif
    const std::string target = "/work/" + name;
    a.insert(a.end(), {"--mount", bind_mount(source, target), "-w", target, image, "ddb-dev"});
    a.insert(a.end(), v.begin(), v.end());
    return run_container(docker, container, a);
}

// "compose run" no reconstruye la imagen si cambio el compose.yaml. Construir siempre exigiria tener red.
static void build_if_changed(const fs::path& docker) {
    const fs::path mark = ".ddb/image";
    const std::string hash = sha256_file("compose.yaml");  // antes de construir, por si se edita mientras tanto
    if (trim(read_file(mark)) == hash) return;

    int rc = run(docker, {"compose", "-f", "compose.yaml", "build", "dev"}, Output::ToStderr);
    check_interrupt();
    if (rc != 0)
        throw Error("no se pudo construir la imagen del proyecto: el motivo esta arriba. "
                    "Si no encuentra la imagen de base, revisa la linea FROM de compose.yaml");
    try {
        // En Linux, el contenedor corre como root y .ddb puede haber quedado a su nombre: solo se pierde la marca.
        fs::create_directories(".ddb");
        if (!fs::exists(".ddb/.gitignore")) write_file(".ddb/.gitignore", "*\n");
        write_file(mark, hash + "\n");
    } catch (const std::exception&) {
        std::cerr << "aviso: no se pudo escribir en .ddb: la imagen se va a revisar en cada comando\n";
    }
}

static int in_container(const Args& v) {
    const fs::path docker = find_docker();
    std::error_code ec;
    if (!fs::is_regular_file("compose.yaml", ec)) throw Error("no hay compose.yaml en esta carpeta: crealo con ddb-dev init");
    require_compose(docker);
    require_daemon(docker);

    std::string out;
    int rc = capture(docker, {"volume", "create", "ddb-home"}, out);
    check_interrupt();
    if (rc != 0) throw Error("no se pudo crear el volumen ddb-home\n" + trim(out));
    build_if_changed(docker);

    const std::string container = container_name();
    Args a{"compose", "-f", "compose.yaml", "run", "--rm", "--name", container};
    if (!interactive_console()) a.push_back("-T");
    a.push_back("dev");
    if (v[0] == "shell") a.push_back("bash");
    else {
        if (v[0] != "ddb") a.push_back("ddb-dev");
        a.insert(a.end(), v.begin(), v.end());
    }
    return run_container(docker, container, a);
}

int main(int argc, char** argv) {
    setup_console();
    try {
        const Args v = utf8_args(argc, argv);
        const std::string mode = v.empty() ? "" : v[0];
        if (mode == "--version") {
            std::cout << "ddb-dev " DDB_DEV_VERSION "\n";
            return 0;
        }
        const bool task = mode == "run" || mode == "debug" || mode == "build" || mode == "init";
        if (mode == "-h" || mode == "--help" || (task && has_help(v))) {
            std::cout << kUsage;
            return 0;
        }
        if (!task && mode != "shell" && mode != "ddb") {
            if (!mode.empty()) std::cerr << "error: comando desconocido: " << mode << "\n\n";
            std::cerr << kUsage;
            return 2;
        }
        if (mode == "shell" && v.size() > 1) throw Error("shell no lleva argumentos");
        watch_interrupts();
        return mode == "init" ? init(v) : in_container(v);
    } catch (const Interrupted&) {
        return 128 + interrupted();
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
