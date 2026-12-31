#include "docker.h"

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <random>

// Entre un comando y otro, un Ctrl+C tiene que cortar todo.
void check_interrupt() {
    if (interrupted()) throw Interrupted{};
}

// Lo mismo que app_id en container/ddb-dev, byte por byte.
std::string app_id(const fs::path& dir) {
    std::string s = to_utf8(dir.filename());
    auto alnum = [](unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    for (char& c : s)
        if (!alnum((unsigned char)c) && c != '.' && c != '_' && c != '-') c = '-';
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), alnum));
    while (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

fs::path find_docker() {
    fs::path docker = find_program("docker");
    if (docker.empty()) throw Error("falta docker: instala Docker Desktop, o Docker Engine con Compose, y revisa que este en el PATH");
    return docker;
}

void require_daemon(const fs::path& docker) {
    std::string out;
    int rc = capture(docker, {"version", "--format", "{{.Server.Version}}"}, out);
    check_interrupt();
    if (rc != 0) throw Error("docker esta instalado pero no responde: ¿esta iniciado?\n" + trim(out));
}

void require_compose(const fs::path& docker) {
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

// Un campo de --mount es CSV: asi entran rutas con comas, comillas o dos puntos.
std::string bind_mount(const fs::path& dir, const std::string& target) {
    std::string source = to_utf8(dir), quoted;
#ifdef _WIN32
    std::replace(source.begin(), source.end(), '/', '\\');  // to_utf8 las da vuelta
#endif
    for (char c : source) quoted += c == '"' ? "\"\"" : std::string(1, c);
    return "type=bind,\"source=" + quoted + "\",target=" + target;
}

std::string container_name() {
    std::random_device rd;
    char name[32];
    snprintf(name, sizeof name, "ddb-dev-%08x%08x", (unsigned)rd(), (unsigned)rd());
    return name;
}

// "compose run" no reconstruye la imagen si cambio el compose.yaml. Construir siempre exigiria tener red.
void build_if_changed(const std::function<int(const Args&)>& execute) {
    const fs::path mark = ".ddb/image";
    // Un repositorio ajeno podria traer .ddb como enlace, para que se escriba en otro lado.
    for (auto p : {".ddb", ".ddb/image", ".ddb/image.tmp", ".ddb/.gitignore", ".ddb/.gitignore.tmp"})
        if (fs::is_symlink(p)) throw Error(std::string(p) + " es un enlace simbolico: borralo");
    const std::string hash = sha256_file("compose.yaml");  // antes de construir, por si se edita mientras tanto
    if (trim(read_file(mark)) == hash) return;

    int rc = execute({"compose", "-f", "compose.yaml", "build", "dev"});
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

bool Job::stopped() {
    std::lock_guard<std::mutex> l(m_);
    return stopped_;
}
bool Job::attach(intptr_t process) {
    std::lock_guard<std::mutex> l(m_);
    process_ = process;
    return !stopped_;
}
void Job::detach() {
    std::lock_guard<std::mutex> l(m_);
    process_ = 0;
}
