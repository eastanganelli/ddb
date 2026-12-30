// ddb: linea de comandos que corre en la computadora de desarrollo.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <thread>

#include "../common/channel.h"
#include "../common/discovery.h"
#include "../common/relay.h"
#include "../common/trust.h"
#include "../common/util.h"

static const char* kUsage =
    "ddb - Desktop Debug Bridge\n\n"
    "Equipos:\n"
    "  ddb devices                          equipos emparejados y visibles en la red\n"
    "  ddb pair [IP:PUERTO] [codigo]        empareja con un equipo que ejecuto \"ddbd pair\"\n"
    "  ddb connect <equipo> <IP[:PUERTO]>   actualiza la direccion de un equipo ya emparejado\n"
    "  ddb info                             sistema y arquitectura del equipo elegido\n"
    "  ddb forget <equipo>                  olvida un equipo\n\n"
    "Apps:\n"
    "  ddb install <carpeta> --id <app> [--exe <ruta>]\n"
    "  ddb push <archivo|carpeta> <app>[/subcarpeta]\n"
    "  ddb apps\n"
    "  ddb start <app> [--exe <ruta>] [--env K=V] [-- argumentos]\n"
    "  ddb logs <app> [-f]\n"
    "  ddb stop <app>\n"
    "  ddb uninstall <app>\n"
    "  ddb path <app>                       carpeta de la app en el equipo\n"
    "  ddb run <carpeta> --id <app> [--exe <ruta>] [--env K=V] [--forward PUERTO] [-- argumentos]\n"
    "                                       instala lo que cambio, inicia y sigue el log\n\n"
    "Debug:\n"
    "  ddb forward <puerto>[:<puerto remoto>]   lleva un puerto local a 127.0.0.1 del equipo\n"
    "  ddb exec <app> [--listen PUERTO] [--env K=V] -- <programa de la app> [argumentos]\n"
    "                                       ejecuta con stdin/stdout conectados (o por un puerto local)\n\n"
    "Con varios equipos emparejados, elegi uno con -s <nombre> o la variable DDB_DEVICE.\n";

static TrustStore g_devices("devices");

struct Args {
    std::string device, id, exe, listen;
    bool follow = false;
    std::vector<std::string> pos, app_args, env, forward;
};

static Args parse_args(const std::vector<std::string>& v) {
    Args a;
    if (const char* d = std::getenv("DDB_DEVICE")) a.device = d;
    for (size_t i = 0; i < v.size(); ++i) {
        auto value = [&]() -> const std::string& {
            if (i + 1 >= v.size()) throw Error("falta el valor de " + v[i]);
            return v[++i];
        };
        if (v[i] == "--") { a.app_args.assign(v.begin() + (long)i + 1, v.end()); break; }
        else if (v[i] == "-s") a.device = value();
        else if (v[i] == "--id") a.id = value();
        else if (v[i] == "--exe") a.exe = value();
        else if (v[i] == "--listen") a.listen = value();
        else if (v[i] == "--env") a.env.push_back(value());
        else if (v[i] == "--forward") a.forward.push_back(value());
        else if (v[i] == "-f") a.follow = true;
        else if (v[i].size() > 1 && v[i][0] == '-') throw Error("opcion desconocida: " + v[i]);
        else a.pos.push_back(v[i]);
    }
    std::replace(a.exe.begin(), a.exe.end(), '\\', '/');
    return a;
}

// ---------- conexion ----------

static std::unique_ptr<Channel> open_session(const Peer& p, int timeout_ms) {
    static const Identity id = Identity::load_or_create("client");
    Socket s = Socket::connect(p.host, p.port, timeout_ms);
    try {
        return Channel::session(std::move(s), false, id, [&](const std::string& fp) { return fp == p.fingerprint; });
    } catch (const Error&) {
        throw Error(p.name + " rechazo la conexion: volve a emparejar con \"ddbd pair\" alla y \"ddb pair\" aca");
    }
}

static Peer pick_device(const std::string& key) {
    if (!key.empty()) {
        if (auto p = g_devices.find(key)) return *p;
        throw Error("no hay ningun equipo emparejado \"" + key + "\"");
    }
    auto all = g_devices.all();
    if (all.empty()) throw Error("no hay equipos emparejados: usa \"ddb pair\"");
    if (all.size() > 1) throw Error("hay varios equipos emparejados: elegi uno con -s <nombre>");
    return all[0];
}

// Un canal por operacion. Si el equipo cambio de IP, lo busca por mDNS y guarda la nueva.
class Device {
public:
    explicit Device(const std::string& key) : peer_(pick_device(key)) {}
    const Peer& peer() const { return peer_; }

    std::unique_ptr<Channel> request(const std::vector<std::string>& req) {
        std::unique_ptr<Channel> ch;
        try {
            ch = open_session(peer_, 2500);
        } catch (const Error& first) {
            for (auto& f : discover(DDB_SERVICE)) {
                if (f.id != peer_.fingerprint.substr(0, 16) || (f.host == peer_.host && f.port == peer_.port)) continue;
                Peer moved = peer_;
                moved.host = f.host;
                moved.port = f.port;
                try {
                    ch = open_session(moved, 2500);
                } catch (const Error&) {
                    continue;
                }
                peer_ = moved;
                g_devices.put(peer_);
                break;
            }
            if (!ch) throw Error(std::string(first.what()) + "\n¿Esta corriendo ddbd en " + peer_.name + "?");
        }
        ch->set_read_timeout(120000);
        ch->send(Msg::Request, req);
        return ch;
    }
    std::vector<std::string> call(const std::vector<std::string>& req) { return request(req)->expect(Msg::Ok); }

private:
    Peer peer_;
};

// ---------- equipos ----------

static int cmd_pair(const Args& a) {
    std::string host, code = a.pos.size() > 2 ? a.pos[2] : "";
    uint16_t port = 0;
    if (a.pos.size() > 1) {
        std::tie(host, port) = parse_host_port(a.pos[1], 0);
    } else {
        printf("Buscando equipos con \"ddbd pair\" abierto...\n");
        auto found = discover(DDB_PAIR_SERVICE, 2500);
        if (!a.device.empty())
            found.erase(std::remove_if(found.begin(), found.end(), [&](const Found& f) { return f.name != a.device; }), found.end());
        if (found.empty()) throw Error("no encontre ninguno. Proba con la direccion que muestra: ddb pair IP:PUERTO");
        if (found.size() > 1) {
            for (auto& f : found) printf("  %-24s %s:%u\n", f.name.c_str(), f.host.c_str(), f.port);
            throw Error("hay varios: elegi uno con ddb pair IP:PUERTO");
        }
        host = found[0].host;
        port = found[0].port;
        printf("Encontrado: %s (%s)\n", found[0].name.c_str(), host.c_str());
    }
    if (code.empty()) {
        printf("Codigo: ");
        std::getline(std::cin, code);
    }
    code.erase(std::remove_if(code.begin(), code.end(), [](unsigned char c) { return isspace(c); }), code.end());
    if (code.size() != 6 || code.find_first_not_of("0123456789") != std::string::npos) throw Error("el codigo tiene 6 digitos");

    Identity id = Identity::load_or_create("client");
    Socket s = Socket::connect(host, port, 5000);
    std::vector<std::string> v;
    try {
        auto ch = Channel::pairing(std::move(s), false, code);
        ch->send(Msg::Request, {id.fingerprint, host_name()});
        v = ch->expect(Msg::Ok);
    } catch (const Error&) {
        throw Error("no se pudo emparejar: codigo incorrecto o vencido");
    }
    if (v.size() != 4 || v[0].size() != 64) throw Error("respuesta invalida");
    Peer p{v[0], printable(v[1]), host, printable(v[2]), parse_host_port("x:" + v[3], 0).second};
    g_devices.put(p);
    printf("Emparejado con %s (%s)\n", p.name.c_str(), p.os.c_str());
    return 0;
}

static int cmd_devices() {
    auto found = discover(DDB_SERVICE);
    auto known = g_devices.all();
    printf("%-24s %-9s %-22s %s\n", "EQUIPO", "SISTEMA", "DIRECCION", "ESTADO");
    auto row = [](const std::string& n, const std::string& os, const std::string& h, uint16_t p, const char* st) {
        printf("%-24s %-9s %-22s %s\n", n.c_str(), os.c_str(), (h + ":" + std::to_string(p)).c_str(), st);
    };
    for (auto p : known) {
        for (auto& f : found)
            if (f.id == p.fingerprint.substr(0, 16)) { p.host = f.host; p.port = f.port; }
        const char* st = "desconectado";
        try {
            auto ch = open_session(p, 1500);
            ch->send(Msg::Request, {"info"});
            ch->expect(Msg::Ok);
            st = "listo";
            g_devices.put(p);
        } catch (const Error&) {}
        row(p.name, p.os, p.host, p.port, st);
    }
    for (auto& f : found) {
        bool paired = std::any_of(known.begin(), known.end(), [&](const Peer& p) { return f.id == p.fingerprint.substr(0, 16); });
        if (!paired) row(f.name, f.os, f.host, f.port, "sin emparejar");
    }
    return 0;
}

// ---------- apps ----------

namespace {
struct LocalFile {
    fs::path path;
    std::string rel;
    uint64_t size = 0;
};
}  // namespace

static std::vector<LocalFile> collect(const fs::path& root) {
    std::vector<LocalFile> out;
    if (fs::is_regular_file(root)) return {{root, to_utf8(root.filename())}};
    if (!fs::is_directory(root)) throw Error("no existe " + to_utf8(root));
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
        if (it->is_symlink() && it->is_directory()) {
            std::cerr << "aviso: se omite el enlace a carpeta " << to_utf8(it->path()) << "\n";
            continue;
        }
        if (it->is_regular_file()) out.push_back({it->path(), to_utf8(it->path().lexically_relative(root))});
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.rel < b.rel; });
    return out;
}

static std::string human(uint64_t b) {
    char s[32];
    if (b >= 1 << 20) snprintf(s, sizeof s, "%.1f MB", (double)b / (1 << 20));
    else snprintf(s, sizeof s, "%.1f KB", (double)b / 1024);
    return s;
}

static void sync_files(Device& dev, const char* cmd, const fs::path& root, const std::string& app, const std::string& sub) {
    auto files = collect(root);
    if (files.empty()) throw Error(to_utf8(root) + " esta vacia");
    std::vector<std::string> shas;
    for (auto& f : files) shas.push_back(sha256_file(f.path, &f.size));

    auto ch = dev.request({cmd, app, sub});
    for (size_t i = 0; i < files.size(); ++i) {
        bool exec = (fs::status(files[i].path).permissions() & fs::perms::owner_exec) != fs::perms::none;
        ch->send(Msg::Request, {files[i].rel, std::to_string(files[i].size), shas[i], exec ? "1" : "0"});
    }
    ch->send(Msg::End);

    std::vector<size_t> need;
    for (;;) {
        Frame f = ch->recv();
        if (f.type == Msg::End) break;
        auto v = f.fields();
        if (f.type == Msg::Error) throw Error(v.empty() ? "error remoto" : printable(v[0], 1000));
        for (auto& s : v) {
            size_t i = std::strtoul(s.c_str(), nullptr, 10);
            if (i >= files.size()) throw Error("respuesta invalida");
            need.push_back(i);
        }
    }
    std::vector<char> buf(64 * 1024);
    for (size_t i : need) {
        std::ifstream in(files[i].path, std::ios::binary);
        if (!in) throw Error("no se pudo leer " + files[i].rel);
        while (in) {
            in.read(buf.data(), (std::streamsize)buf.size());
            if (in.gcount() > 0) ch->send_data(buf.data(), (size_t)in.gcount());
        }
        ch->send(Msg::End);
    }
    auto r = ch->expect(Msg::Ok);
    if (r.size() != 4) throw Error("respuesta invalida");
    printf("%s en %s: %s de %zu archivos enviados (%s)", app.c_str(), dev.peer().name.c_str(), r[0].c_str(), files.size(),
           human(std::strtoull(r[1].c_str(), nullptr, 10)).c_str());
    if (r[2] != "0") printf(", %s borrados", r[2].c_str());
    printf("%s\n", r[3] == "1" ? "; la app estaba corriendo y se detuvo" : "");
}

// Los codigos de una app que se cayo no dicen nada por si solos.
static std::string describe_exit(const std::string& os, int code) {
    static const std::pair<uint32_t, const char*> windows[] = {
        {0xC0000005, "acceso a memoria invalido"}, {0xC00000FD, "desborde de pila"},
        {0xC0000135, "falta una DLL"},             {0xC0000139, "una DLL no tiene la funcion esperada"},
        {0xC000007B, "DLL o .exe de otra arquitectura"}, {0xC0000094, "division entera por cero"},
        {0xC0000409, "abortada por el runtime"},   {0xC0000374, "memoria del heap danada"},
        {0xE0434352, "excepcion de .NET sin capturar"}, {0x40010005, "Ctrl+C"}};
    static const std::pair<int, const char*> posix[] = {
        {134, "abortada (SIGABRT)"}, {136, "error aritmetico (SIGFPE)"}, {137, "terminada a la fuerza (SIGKILL)"},
        {138, "SIGBUS"}, {139, "acceso a memoria invalido (SIGSEGV)"}, {143, "detenida (SIGTERM)"}};
    if (os == "windows") {
        if (code >= 0 && code < 0x10000) return std::to_string(code);
        char hex[16];
        snprintf(hex, sizeof hex, "0x%08X", (unsigned)code);
        for (auto& [c, text] : windows) if (c == (uint32_t)code) return std::string(hex) + ": " + text;
        return hex;
    }
    for (auto& [c, text] : posix) if (c == code) return std::to_string(code) + ": " + text;
    return std::to_string(code);
}

static int show_logs(Device& dev, const std::string& app, bool follow) {
    auto ch = dev.request({"logs", app, follow ? "1" : "0"});
    if (follow) ch->set_read_timeout(-1);
    for (;;) {
        Frame f = ch->recv();
        if (f.type == Msg::Data) {
            fwrite(f.raw.data(), 1, f.raw.size(), stdout);
        } else if (f.type == Msg::Exit) {
            auto v = f.fields();
            int code = v.empty() ? 1 : std::atoi(v[0].c_str());
            if (follow) std::cerr << "[" << app << " termino con codigo " << describe_exit(dev.peer().os, code) << "]\n";
            if (!follow) return 0;
            return code != 0 && (code & 0xff) == 0 ? 1 : code;  // el shell solo ve 8 bits
        } else if (f.type == Msg::Error) {
            auto v = f.fields();
            throw Error(v.empty() ? "error remoto" : printable(v[0], 1000));
        } else {
            return 0;
        }
    }
}

static std::vector<std::string> launch_request(const char* cmd, const std::string& app, const std::string& exe,
                                               const std::vector<std::string>& env, const std::vector<std::string>& args) {
    std::vector<std::string> req{cmd, app, exe, std::to_string(env.size())};
    req.insert(req.end(), env.begin(), env.end());
    req.insert(req.end(), args.begin(), args.end());
    return req;
}

// ---------- tuneles ----------

namespace {
struct Forward {
    std::shared_ptr<Socket> srv;
    uint16_t remote;
};
}  // namespace

static Forward open_forward(const std::string& spec) {
    auto parts = split(spec, ':');
    if (parts.size() > 2) throw Error("puerto invalido: usa LOCAL o LOCAL:REMOTO");
    uint16_t local = parse_host_port("x:" + parts[0], 0).second, remote = parse_host_port("x:" + parts.back(), 0).second;
    return {std::make_shared<Socket>(Socket::listen(local, nullptr, true)), remote};
}

// Atiende cada conexion local con su propio canal hacia el agente.
template <class F>
static void serve(const Socket& srv, F handle) {
    for (;;) {
        Socket c = srv.accept(nullptr);
        if (!c.valid()) return;
        std::thread([handle, s = std::move(c)]() mutable {
            try { handle(s); } catch (const std::exception& e) { std::cerr << "[tunel] " << e.what() << "\n"; }
        }).detach();
    }
}

static void serve_forward(Device dev, Forward f) {
    serve(*f.srv, [dev, f](Socket& s) mutable {
        auto ch = dev.request({"forward", std::to_string(f.remote)});
        ch->expect(Msg::Ok);
        relay(*ch, s, false);
    });
}

static int exec_over(Device dev, const std::vector<std::string>& req, Socket& s) {
    auto ch = dev.request(req);
    ch->expect(Msg::Ok);
    relay(*ch, s, false);
    auto v = ch->expect(Msg::Exit);
    return v.empty() ? 1 : std::atoi(v[0].c_str());
}

static int cmd_exec(const Args& a) {
    if (a.app_args.empty()) throw Error("falta el programa: ddb exec <app> -- <programa> [argumentos]");
    Device dev(a.device);
    auto req = launch_request("exec", a.pos[1], a.app_args[0], a.env, {a.app_args.begin() + 1, a.app_args.end()});
    if (a.listen.empty()) {
        std::thread writer;
        Socket s = stdio_socket(writer);
        int code = exec_over(dev, req, s);
        s.shutdown_write();
        writer.join();
        std::_Exit(code);  // el hilo que lee stdin puede seguir bloqueado
    }
    Socket srv = Socket::listen(parse_host_port("x:" + a.listen, 0).second, nullptr, true);
    std::cerr << "Escuchando en 127.0.0.1:" << a.listen << "\n";
    serve(srv, [dev, req](Socket& s) { exec_over(dev, req, s); });
    return 0;
}

static void start_app(Device& dev, const std::string& app, const Args& a) {
    auto r = dev.call(launch_request("start", app, a.exe, a.env, a.app_args));
    printf("%s iniciada en %s (pid %s)\n", app.c_str(), dev.peer().name.c_str(), r.empty() ? "?" : r[0].c_str());
}

static void install(Device& dev, const Args& a) {
    if (!is_valid_app_id(a.id)) throw Error("indica --id <app> (letras, numeros, punto, guion o guion bajo)");
    sync_files(dev, "install", to_path(a.pos[1]), a.id, "");
    if (!a.exe.empty()) dev.call({"set-exe", a.id, a.exe});
}

static int dispatch(const Args& a) {
    if (a.pos.empty()) { std::cerr << kUsage; return 2; }
    const std::string& cmd = a.pos[0];
    auto need = [&](size_t n) { if (a.pos.size() != n + 1) throw Error("uso incorrecto de \"" + cmd + "\": mira ddb --help"); };

    if (cmd == "devices") { need(0); return cmd_devices(); }
    if (cmd == "pair") return cmd_pair(a);
    if (cmd == "forget") {
        need(1);
        if (!g_devices.remove(a.pos[1])) throw Error("no hay ningun equipo \"" + a.pos[1] + "\"");
        printf("Olvidado. Para quitar el permiso del otro lado: ddbd revoke %s\n", host_name().c_str());
        return 0;
    }
    if (cmd == "install") {
        need(1);
        Device dev(a.device);
        install(dev, a);
        return 0;
    }
    if (cmd == "run") {
        need(1);
        Device dev(a.device);
        install(dev, a);
        for (auto& f : a.forward) std::thread(serve_forward, dev, open_forward(f)).detach();
        start_app(dev, a.id, a);
        return show_logs(dev, a.id, true);
    }
    if (cmd == "push") {
        need(2);
        size_t slash = a.pos[2].find('/');
        Device dev(a.device);
        sync_files(dev, "push", to_path(a.pos[1]), a.pos[2].substr(0, slash), slash == std::string::npos ? "" : a.pos[2].substr(slash + 1));
        return 0;
    }
    if (cmd == "apps") {
        need(0);
        Device dev(a.device);
        auto v = dev.call({"apps"});
        if (v.empty()) printf("No hay apps instaladas en %s\n", dev.peer().name.c_str());
        for (size_t i = 0; i + 1 < v.size(); i += 2) printf("%-24s %s\n", printable(v[i]).c_str(), printable(v[i + 1]).c_str());
        return 0;
    }
    if (cmd == "start") { need(1); Device dev(a.device); start_app(dev, a.pos[1], a); return 0; }
    if (cmd == "logs") { need(1); Device dev(a.device); return show_logs(dev, a.pos[1], a.follow); }
    if (cmd == "exec") { need(1); return cmd_exec(a); }
    if (cmd == "forward") {
        need(1);
        Forward f = open_forward(a.pos[1]);
        std::cerr << "127.0.0.1:" << split(a.pos[1], ':')[0] << " -> puerto " << f.remote << " del equipo. Ctrl+C para cerrar.\n";
        serve_forward(Device(a.device), f);
        return 0;
    }
    if (cmd == "path") { need(1); Device dev(a.device); printf("%s\n", dev.call({"path", a.pos[1]}).at(0).c_str()); return 0; }
    if (cmd == "info") {
        need(0);
        Device dev(a.device);
        auto v = dev.call({"info"});
        printf("%s %s %s\n", printable(v.at(1)).c_str(), printable(v.at(2)).c_str(), printable(v.at(0)).c_str());
        return 0;
    }
    if (cmd == "connect") {
        need(2);
        Peer p = pick_device(a.pos[1]);
        std::tie(p.host, p.port) = parse_host_port(a.pos[2], kDefaultPort);
        open_session(p, 5000);
        g_devices.put(p);
        printf("%s ahora esta en %s:%u\n", p.name.c_str(), p.host.c_str(), p.port);
        return 0;
    }
    if (cmd == "stop") {
        need(1);
        Device dev(a.device);
        auto r = dev.call({"stop", a.pos[1]});
        printf("%s\n", !r.empty() && r[0] == "1" ? "Detenida" : "No estaba corriendo");
        return 0;
    }
    if (cmd == "uninstall") { need(1); Device dev(a.device); dev.call({"uninstall", a.pos[1]}); printf("Desinstalada\n"); return 0; }
    throw Error("comando desconocido: " + cmd);
}

int main(int argc, char** argv) {
    setup_console();
    try {
        net_init();
        auto v = utf8_args(argc, argv);
        for (auto& s : v) {
            if (s == "--") break;
            if (s == "-h" || s == "--help") { std::cout << kUsage; return 0; }
        }
        return dispatch(parse_args(v));
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
