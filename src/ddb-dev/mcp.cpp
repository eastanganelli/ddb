// Servidor MCP (https://modelcontextprotocol.io), revision 2026-07-28, sin SDK. Tambien atiende a clientes anteriores,
// que empiezan con "initialize". stdout es solo del protocolo: cualquier otro mensaje va a stderr.
#include "mcp.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "docker.h"
#include "json.hpp"

using json = nlohmann::json;

namespace {
const char* kVersion = "2026-07-28";
const std::vector<std::string> kLegacy = {"2025-11-25", "2025-06-18"};
const std::vector<std::string> kTargets = {"windows-x64", "linux-x64", "linux-arm64", "macos-x64", "macos-arm64"};
const char* kInstructions =
    "Mira y compila un proyecto de escritorio con ddb-dev, en un contenedor. Empeza por inspect. "
    "build devuelve los errores del compilador. No puede ejecutar la app ni usar la otra PC: "
    "para eso, la persona corre \"ddb-dev run\" o \"ddb-dev debug\" en su terminal.";

struct RpcError {
    int code;
    std::string message;
    json data = nullptr;
};

std::string lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
bool starts(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }
bool ends(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
bool one_of(const std::string& s, const std::vector<std::string>& v) { return std::find(v.begin(), v.end(), s) != v.end(); }

// ---- Lo que no se muestra ----

bool is_env(const std::string& name) { return name == ".env" || starts(name, ".env.") || ends(name, ".env"); }

bool is_secret(const std::string& raw) {
    const std::string n = lower(raw);
    if (is_env(n) || starts(n, "id_rsa") || starts(n, "id_ed25519") || starts(n, "id_ecdsa") || starts(n, "credentials") || starts(n, "secrets")) return true;
    for (auto e : {".pem", ".key", ".pfx", ".p12", ".jks", ".keystore", ".kdbx", ".ppk"}) if (ends(n, e)) return true;
    return one_of(n, {".npmrc", ".pypirc", ".netrc", "_netrc", ".git-credentials", ".ssh", ".aws", ".azure", ".gnupg", ".docker", ".kube"});
}

bool is_noise(const std::string& name) {
    return one_of(name, {".git", ".ddb", ".vs", ".idea", ".vscode", ".cache", ".venv", "venv", "__pycache__", "node_modules", "target", "bin", "obj", "build", "dist"});
}

void replace_all(std::string& s, const std::string& from, const std::string& to) {
    for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
}

const char* kHidden = "[oculto]";

// Credenciales con formato conocido, y usuario:clave en una URL.
void hide_tokens(std::string& s) {
    auto word = [](char c) { return std::isalnum((unsigned char)c) || c == '_' || c == '-'; };
    for (auto prefix : {"ghp_", "gho_", "ghs_", "ghu_", "github_pat_", "glpat-", "sk-", "AKIA", "ASIA", "xoxb-", "xoxp-", "npm_", "AIza", "eyJ"}) {
        for (size_t p = 0; (p = s.find(prefix, p)) != std::string::npos;) {
            size_t e = p;
            bool digit = false;
            while (e < s.size() && (word(s[e]) || s[e] == '.')) digit |= std::isdigit((unsigned char)s[e++]) != 0;
            if ((p == 0 || !word(s[p - 1])) && e - p >= 20 && digit) {
                s.replace(p, e - p, kHidden);
                p += std::strlen(kHidden);
            } else p += std::strlen(prefix);
        }
    }
    for (size_t p = 0; (p = s.find("-----BEGIN ", p)) != std::string::npos;) {
        size_t line = s.find('\n', p), e = s.find("-----END ", p);
        if (s.substr(p, line - p).find("PRIVATE KEY") == std::string::npos) { p += 11; continue; }
        s.replace(p, (e == std::string::npos ? s.size() : e) - p, kHidden);
        p += std::strlen(kHidden);
    }
    for (size_t p = 0; (p = s.find("://", p)) != std::string::npos;) {
        p += 3;
        size_t e = s.find_first_of("/ \t\r\n\"'<>", p), at = s.rfind('@', e == std::string::npos ? e : e - 1);
        if (e == p || at == std::string::npos || at < p) continue;
        s.replace(p, at - p, kHidden);
    }
}

// Para archivos de configuracion: oculta el valor de "password: x", "API_KEY=x", etc. En la salida de un
// compilador no se usa, porque taparia codigo como "token = next()".
std::string hide_assignments(const std::string& text) {
    std::string out;
    for (auto& line : split(text, '\n')) {
        const std::string l = lower(line);
        size_t cut = std::string::npos;
        for (auto key : {"password", "passwd", "secret", "token", "api_key", "apikey", "api-key", "access_key", "private_key", "credential", "connectionstring"}) {
            size_t k = l.find(key);
            if (k == std::string::npos) continue;
            size_t sep = l.find_first_of(":=>", k);
            if (sep != std::string::npos && !trim(line.substr(sep + 1)).empty()) cut = std::min(cut, sep + 1);
        }
        out += (cut == std::string::npos ? line : line.substr(0, cut) + " " + kHidden) + "\n";
    }
    if (!out.empty()) out.pop_back();
    return out;
}

// JSON exige UTF-8 valido, y un compilador puede escribir cualquier cosa. Tambien quita colores y retornos de carro.
std::string clean(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        if (c == 27 && i + 1 < s.size() && s[i + 1] == '[') {
            for (i += 2; i < s.size() && !((unsigned char)s[i] >= 0x40 && (unsigned char)s[i] <= 0x7e); ++i) {}
            ++i;
            continue;
        }
        if (c < 0x80) {
            if (c >= 32 || c == '\n' || c == '\t') out += (char)c;
            ++i;
            continue;
        }
        size_t n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : 2;
        const std::string seq = s.substr(i, n);
        json probe = seq;
        bool valid = c >= 0xc2 && seq.size() == n;
        if (valid) try { (void)probe.dump(); } catch (const json::exception&) { valid = false; }
        out += valid ? seq : "?";
        i += valid ? n : 1;
    }
    return out;
}

std::string tail(const std::string& s, size_t max) {
    if (s.size() <= max) return s;
    size_t p = s.find('\n', s.size() - max);
    return "[se omite el principio]\n" + s.substr(p == std::string::npos ? s.size() - max : p + 1);
}

// ---- El servidor ----

class Server {
public:
    explicit Server(const fs::path& root) : root_(root) {}

    int serve() {
        // Con SIGTERM hay que borrar el contenedor, y la lectura de stdin no se puede interrumpir de forma portable.
        std::thread([this] {
            while (!interrupted()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
            stop_build();
            std::_Exit(128 + interrupted());
        }).detach();
        for (std::string line; std::getline(std::cin, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) receive(line);
        }
        stop_build();
        return 0;
    }

private:
    struct Build {
        json id;
        std::string container = container_name();
        Job job;
        std::thread thread;
        bool done = false, cancelled = false;  // con m_
    };

    void send(json message) {
        message["jsonrpc"] = "2.0";
        const std::string s = message.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
        std::lock_guard<std::mutex> l(out_);
        fwrite(s.data(), 1, s.size(), stdout);
        fflush(stdout);
    }
    void reply(const json& id, json result, bool cacheable = false) {
        result["resultType"] = "complete";
        result["_meta"] = {{"io.modelcontextprotocol/serverInfo", info()}};
        if (cacheable) {
            result["ttlMs"] = 3600000;
            result["cacheScope"] = "public";
        }
        send({{"id", id}, {"result", std::move(result)}});
    }
    void fail(const json& id, const RpcError& e) {
        json error = {{"code", e.code}, {"message", e.message}};
        if (!e.data.is_null()) error["data"] = e.data;
        json m = {{"error", std::move(error)}};
        if (!id.is_null()) m["id"] = id;
        send(std::move(m));
    }
    void reply_text(const json& id, const std::string& text, bool error = false) {
        reply(id, {{"content", {{{"type", "text"}, {"text", text}}}}, {"isError", error}});
    }
    static json info() { return {{"name", "ddb-dev"}, {"version", DDB_DEV_VERSION}}; }

    void receive(const std::string& line) {
        json m = json::parse(line, nullptr, false);
        if (m.is_discarded()) return fail(nullptr, {-32700, "JSON invalido"});
        if (!m.is_object() || m.value("jsonrpc", json()) != "2.0" || !m.contains("method") || !m["method"].is_string())
            return fail(nullptr, {-32600, "pedido invalido"});
        const std::string method = m["method"];
        const json params = m.contains("params") ? m["params"] : json::object();
        if (!m.contains("id")) {
            if (method == "notifications/cancelled" && params.is_object() && params.contains("requestId")) cancel(params["requestId"]);
            return;
        }
        const json id = m["id"];
        if (!id.is_string() && !id.is_number_integer()) return fail(nullptr, {-32600, "id invalido"});
        try {
            if (!params.is_object()) throw RpcError{-32602, "params tiene que ser un objeto"};
            handle(id, method, params);
        } catch (const RpcError& e) {
            fail(id, e);
        } catch (const std::exception& e) {
            fail(id, {-32603, clean(e.what())});
        }
    }

    void handle(const json& id, const std::string& method, const json& params) {
        if (method == "initialize") {
            const json asked = params.value("protocolVersion", json());
            legacy_ = true;
            return reply(id, {{"protocolVersion", asked.is_string() && one_of(asked, kLegacy) ? asked : json(kLegacy[0])},
                              {"capabilities", {{"tools", json::object()}}}, {"serverInfo", info()}, {"instructions", kInstructions}});
        }
        const json meta = params.value("_meta", json::object());
        if (meta.is_object() && meta.contains("io.modelcontextprotocol/protocolVersion")) {
            const json& v = meta["io.modelcontextprotocol/protocolVersion"];
            if (v != kVersion) throw RpcError{-32022, "Unsupported protocol version", {{"supported", {kVersion}}, {"requested", v}}};
            if (!meta.contains("io.modelcontextprotocol/clientCapabilities") || !meta["io.modelcontextprotocol/clientCapabilities"].is_object())
                throw RpcError{-32602, "falta _meta[\"io.modelcontextprotocol/clientCapabilities\"]"};
        } else if (!legacy_) {
            throw RpcError{-32602, "falta _meta[\"io.modelcontextprotocol/protocolVersion\"]"};
        }

        if (method == "server/discover")
            return reply(id, {{"supportedVersions", {kVersion}}, {"capabilities", {{"tools", json::object()}}}, {"instructions", kInstructions}}, true);
        if (method == "ping" && legacy_) return reply(id, json::object());
        if (method == "tools/list") return reply(id, {{"tools", tools()}}, true);
        if (method == "tools/call") return call(id, params);
        throw RpcError{-32601, "metodo desconocido: " + method};
    }

    static json tools() {
        return {{{"name", "inspect"},
                 {"title", "Mirar el proyecto"},
                 {"description", "Archivos del proyecto, contenido de los que dicen como se compila y estado de compose.yaml. "
                                 "No muestra .env ni credenciales. No necesita Docker."},
                 {"inputSchema", {{"type", "object"}, {"additionalProperties", false}}},
                 {"annotations", {{"readOnlyHint", true}, {"openWorldHint", false}}}},
                {{"name", "build"},
                 {"title", "Compilar"},
                 {"description", "Compila el proyecto en Release, en su contenedor, y devuelve la salida del compilador. Deja el resultado en "
                                 ".ddb/out/<target>. Necesita Docker y un compose.yaml creado con \"ddb-dev init\". La primera vez construye "
                                 "la imagen y puede tardar varios minutos."},
                 {"inputSchema",
                  {{"type", "object"},
                   {"additionalProperties", false},
                   {"properties",
                    {{"target", {{"type", "string"}, {"enum", kTargets}, {"description", "Sistema de destino. Por defecto, el de compose.yaml"}}},
                     {"project", {{"type", "string"}, {"description", ".csproj, binario de Cargo o script principal, si hay varios. Relativo al proyecto"}}},
                     {"exe", {{"type", "string"}, {"description", "Ejecutable a elegir, si la compilacion genera varios"}}}}}}},
                 {"annotations", {{"readOnlyHint", false}, {"destructiveHint", false}, {"idempotentHint", true}, {"openWorldHint", true}}}}};
    }

    void call(const json& id, const json& params) {
        const json name = params.value("name", json());
        const json args = params.value("arguments", json::object());
        if (name != "inspect" && name != "build") throw RpcError{-32602, "herramienta desconocida"};
        try {
            if (!args.is_object()) throw Error("arguments tiene que ser un objeto");
            const std::vector<std::string> known = name == "build" ? std::vector<std::string>{"target", "project", "exe"} : std::vector<std::string>{};
            for (auto& [k, v] : args.items()) {
                if (!one_of(k, known)) throw Error("argumento desconocido: " + k);
                if (!v.is_string()) throw Error(k + " tiene que ser un texto");
            }
            if (name == "inspect") reply_text(id, inspect());
            else start_build(id, args);
        } catch (const std::exception& e) {
            reply_text(id, "error: " + show(e.what()), true);
        }
    }

    // ---- inspect ----

    // Una junction de Windows no cuenta como enlace simbolico: por eso se mira ademas la ruta real.
    bool is_inside(const fs::path& relative) {
        std::error_code ec;
        const fs::path real = fs::canonical(root_ / relative, ec);
        return !ec && std::mismatch(root_.begin(), root_.end(), real.begin(), real.end()).first == root_.end();
    }

    // Solo archivos comunes: un enlace simbolico podria llevar fuera del proyecto.
    std::string read_inside(const fs::path& relative) {
        fs::path p = root_;
        for (const fs::path& part : relative) {
            p /= part;
            if (fs::is_symlink(fs::symlink_status(p))) return "";
        }
        std::error_code ec;
        if (!is_inside(relative) || !fs::is_regular_file(p, ec) || fs::file_size(p, ec) > (1u << 20)) return "";
        return read_file(p);
    }

    struct Listing {
        std::vector<fs::path> files;  // relativos
        std::vector<fs::path> env;
        bool cut = false;
    };
    void walk(const fs::path& relative, int depth, Listing& out) {
        std::error_code ec;
        std::vector<fs::directory_entry> entries;
        for (fs::directory_iterator it(root_ / relative, ec), end; !ec && it != end; it.increment(ec)) {
            if (entries.size() >= 2000) { out.cut = true; break; }
            entries.push_back(*it);
        }
        std::sort(entries.begin(), entries.end());
        for (auto& e : entries) {
            const std::string name = to_utf8(e.path().filename());
            const fs::path rel = relative / e.path().filename();
            if (e.is_symlink(ec)) continue;
            const bool dir = e.is_directory(ec);
            if (!dir && is_env(lower(name))) out.env.push_back(rel);
            if (is_secret(name) || (dir && is_noise(name))) continue;
            if (!is_inside(rel)) continue;
            if (dir) {
                if (depth < 4) walk(rel, depth + 1, out);
                else out.cut = true;
            } else if (out.files.size() < 400) out.files.push_back(rel);
            else out.cut = true;
        }
    }

    // Los valores de los .env del proyecto, para taparlos si aparecen en otro lado.
    std::vector<std::string> env_values() {
        Listing l;
        walk({}, 0, l);
        std::vector<std::string> values;
        for (auto& f : l.env)
            for (auto& line : split(read_inside(f), '\n')) {
                size_t eq = line.find('=');
                if (eq == std::string::npos || trim(line)[0] == '#') continue;
                std::string v = trim(line.substr(eq + 1));
                if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
                if (v.size() >= 6) values.push_back(v);
            }
        std::sort(values.begin(), values.end(), [](auto& a, auto& b) { return a.size() > b.size(); });
        return values;
    }

    std::string show(std::string s) {
        for (auto& v : env_values()) replace_all(s, v, kHidden);
        s = clean(s);
        hide_tokens(s);
        return s;
    }

    static bool describes_build(const std::string& name) {
        const std::string n = lower(name);
        return one_of(n, {"cmakelists.txt", "cargo.toml", "package.json", "pyproject.toml", "requirements.txt", "makefile", "meson.build",
                          "configure.ac", "compose.yaml", "ddb.json", "directory.build.props", "global.json"}) ||
               ends(n, ".csproj") || ends(n, ".sln") || ends(n, ".slnx");
    }

    std::string inspect() {
        Listing l;
        walk({}, 0, l);
        std::string out = "Proyecto: " + to_utf8(root_.filename()) + "\n";
        const std::string target = compose_target(), compose = read_inside("compose.yaml");
        if (compose.empty()) out += "compose.yaml: no hay. Sin el no se puede compilar: la persona tiene que correr \"ddb-dev init\" en esta carpeta.\n";
        else out += "compose.yaml: listo" + (target.empty() ? "" : ", para " + target) + "\n";
        out += "\nArchivos:\n";
        for (auto& f : l.files) out += "  " + to_utf8(f) + "\n";
        if (l.cut) out += "  [hay mas]\n";
        size_t shown = 0;
        for (auto& f : l.files) {
            if (!describes_build(to_utf8(f.filename()))) continue;
            std::string text = read_inside(f);
            if (text.empty()) continue;
            if (++shown > 12) { out += "\n[hay mas archivos de compilacion]\n"; break; }
            if (text.size() > 12000) text = text.substr(0, 12000) + "\n[cortado]";
            out += "\n--- " + to_utf8(f) + " ---\n" + hide_assignments(text) + "\n";
        }
        return show(out);
    }

    // ---- build ----

    // init deja escrito en el encabezado para que sistema preparo la imagen.
    std::string compose_target() {
        const std::string first = split(read_inside("compose.yaml"), '\n')[0];
        for (auto& t : kTargets) if (first.find(" para " + t + ".") != std::string::npos) return t;
        return "";
    }
    // La misma carpeta que usa "ddb-dev build": CMake no acepta que cambie.
    std::string work_dir() {
        for (auto& line : split(read_inside("compose.yaml"), '\n')) {
            const std::string l = trim(line), key = "working_dir: /work/";
            if (starts(l, key) && is_valid_app_id(l.substr(key.size()))) return l.substr(std::strlen("working_dir: "));
        }
        const std::string id = app_id(root_);
        if (id.empty()) throw Error("el nombre de la carpeta no sirve como nombre de app: renombrala");
        return "/work/" + id;
    }

    void start_build(const json& id, const json& args) {
        Args options;
        std::string target = args.value("target", "");
        if (read_inside("compose.yaml").empty()) throw Error("no hay compose.yaml en el proyecto: la persona tiene que crearlo con \"ddb-dev init\"");
        if (target.empty()) target = compose_target();
        if (target.empty()) throw Error("indica target: compose.yaml no dice para que sistema es");
        if (!one_of(target, kTargets)) throw Error("target desconocido: " + target);
        options = {"--target", target};
        for (auto k : {"project", "exe"}) {
            if (!args.contains(k)) continue;
            const std::string v = args[k];
            if (!is_safe_relative(v) || v[0] == '-') throw Error(std::string(k) + " tiene que ser una ruta dentro del proyecto");
            options.insert(options.end(), {std::string("--") + k, v});
        }
        {
            std::lock_guard<std::mutex> l(m_);
            if (build_ && !build_->done) throw Error("ya hay una compilacion en curso: espera a que termine");
        }
        if (build_) build_->thread.join();
        build_ = std::make_unique<Build>();
        build_->id = id;
        Build* b = build_.get();
        b->thread = std::thread([this, b, options] {
            std::string text;
            bool error = true;
            try {
                error = !compile(*b, options, text);
            } catch (const std::exception& e) {
                text += std::string("error: ") + e.what();
            } catch (const Interrupted&) {
                remove(*b);  // por si se alcanzo a crear despues de cortar
            }
            try {
                text = show(tail(text, 30000));
            } catch (const std::exception&) {
                text = "error: no se pudo leer la salida";
            }
            bool cancelled;
            {
                std::lock_guard<std::mutex> l(m_);
                b->done = true;
                cancelled = b->cancelled;
            }
            if (!cancelled) reply_text(b->id, text, error);
        });
    }

    bool compile(Build& b, const Args& options, std::string& text) {
        const fs::path docker = find_docker();
        require_compose(docker);
        require_daemon(docker);
        auto check = [&] { if (b.job.stopped()) throw Interrupted{}; };
        build_if_changed([&](const Args& a) {
            check();
            int rc = capture(docker, a, text, &b.job);
            check();
            if (rc == 0) text.clear();
            return rc;
        });
        check();

        std::string image;
        if (capture(docker, {"compose", "-f", "compose.yaml", "config", "--images", "dev"}, image, &b.job) != 0) throw Error("compose.yaml no es valido\n" + image);
        const auto lines = split(trim(image), '\n');  // docker puede escribir advertencias antes
        image = trim(lines.back());
        if (image.empty() || !std::isalnum((unsigned char)image[0]) || image.find(' ') != std::string::npos) throw Error("no se pudo saber la imagen de compose.yaml");
        check();

        // Con "docker run" y no con Compose: asi no entran ddb-home, que tiene el emparejamiento, ni otros volumenes,
        // variables o permisos de compose.yaml. Los paquetes descargados van en un volumen de este proyecto.
        const std::string work = work_dir(), path = to_utf8(root_);
        Args a{"run", "--rm", "--name", b.container, "--init", "--security-opt", "no-new-privileges",
               "--mount", bind_mount(root_, work), "--mount", "type=volume,source=ddb-mcp-" + sha256_hex(path.data(), path.size()).substr(0, 16) + ",target=/root",
               "-w", work, image, "ddb-dev", "build"};
        a.insert(a.end(), options.begin(), options.end());
        const int rc = capture(docker, a, text, &b.job);
        check();
        if (rc != 0) text += "\nLa compilacion fallo (codigo " + std::to_string(rc) + ")";
        return rc == 0;
    }

    void cancel(const json& id) {
        {
            std::lock_guard<std::mutex> l(m_);
            if (!build_ || build_->done || build_->id != id) return;
            build_->cancelled = true;
        }
        kill_build();
    }
    void kill_build() {
        build_->job.stop();
        remove(*build_);
    }
    static void remove(const Build& b) {
        std::string ignored;
        try {
            capture(find_docker(), {"rm", "-f", b.container}, ignored);
        } catch (const std::exception&) {
        }
    }
    void stop_build() {
        std::lock_guard<std::mutex> once(stop_);
        if (!build_ || !build_->thread.joinable()) return;
        bool running;
        {
            std::lock_guard<std::mutex> l(m_);
            running = !build_->done;
            build_->cancelled = true;
        }
        if (running) kill_build();
        build_->thread.join();
    }

    const fs::path root_;
    bool legacy_ = false;
    std::mutex out_, m_, stop_;
    std::unique_ptr<Build> build_;
};
}  // namespace

int serve_mcp(const std::string& folder) {
    std::string where = folder;
    if (where.empty()) {
#ifdef _WIN32
        if (const wchar_t* d = _wgetenv(L"CLAUDE_PROJECT_DIR")) where = to_utf8(fs::path(d));
#else
        if (const char* d = std::getenv("CLAUDE_PROJECT_DIR")) where = d;
#endif
    }
    std::error_code ec;
    const fs::path root = fs::canonical(where.empty() ? fs::current_path() : to_path(where), ec);
    if (ec || !fs::is_directory(root, ec)) throw Error("no existe la carpeta del proyecto: " + where);
    if (root == root.root_path()) throw Error("indica la carpeta del proyecto: ddb-dev mcp <carpeta>");
    fs::current_path(root);
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    watch_interrupts();
    std::cerr << "ddb-dev mcp: " << to_utf8(root) << "\n";
    return Server(root).serve();
}
