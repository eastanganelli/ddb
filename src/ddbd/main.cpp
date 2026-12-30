// ddbd: agente que corre en el equipo donde se prueban las apps.
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <thread>

#include "../common/channel.h"
#include "../common/discovery.h"
#include "../common/relay.h"
#include "../common/trust.h"
#include "../common/util.h"
#include "apps.h"
#include "autostart.h"
#include "debug_output.h"

static const char* kUsage =
    "ddbd - agente de Desktop Debug Bridge\n\n"
    "  ddbd [opciones]            inicia el agente\n"
    "  ddbd pair                  muestra un codigo para emparejar una computadora\n"
    "  ddbd peers                 lista las computadoras autorizadas\n"
    "  ddbd revoke <nombre>       quita la autorizacion\n"
    "  ddbd autostart on|off      inicia el agente al entrar a la sesion\n\n"
    "Opciones:\n"
    "  --port N         puerto (por defecto 47800)\n"
    "  --no-mdns        no anunciarse en la red\n"
    "  --allow-public   aceptar conexiones desde IP publicas\n"
    "  --allow-admin    permitir correr como root/administrador\n";

static std::atomic<bool> g_stop{false};
static std::atomic<int> g_clients{0};
static TrustStore g_peers("authorized");

struct Options {
    uint16_t port = kDefaultPort;
    bool mdns = true, allow_public = false, allow_admin = false;
};

// start/exec: [cmd, app, exe, cantidad de variables, CLAVE=valor..., argumentos...]
static std::pair<std::vector<std::string>, std::vector<std::string>> launch_args(const std::vector<std::string>& req) {
    size_t n = req.size() > 3 ? std::strtoul(req[3].c_str(), nullptr, 10) : 0;
    if (req.size() < 4 || n > req.size() - 4) throw Error("faltan argumentos");
    auto first = req.begin() + 4, split = first + (long)n;
    std::vector<std::string> env(first, split), args(split, req.end());
    for (auto& s : req) if (s.find('\0') != std::string::npos) throw Error("argumento invalido");
    for (auto& e : env) if (e.find('=') == std::string::npos || e[0] == '=') throw Error("variable invalida: usa CLAVE=valor");
    return {env, args};
}

// Conecta con un puerto de este equipo. Espera un poco: el debugger puede estar todavia arrancando.
static void forward(Channel& ch, uint16_t port) {
    Socket s;
    for (int i = 0; !s.valid(); ++i) {
        try {
            s = Socket::connect("127.0.0.1", port, 1000);
        } catch (const Error&) {
            if (i >= 60 || ch.readable(250)) throw Error("nada escucha en el puerto " + std::to_string(port));
        }
    }
    ch.send(Msg::Ok);
    relay(ch, s, true);
}

static void handle_request(Channel& ch, Apps& apps) {
    auto req = ch.expect(Msg::Request);
    if (req.empty()) throw Error("pedido vacio");
    const std::string cmd = req[0];
    auto arg = [&](size_t i) -> const std::string& {
        if (req.size() <= i) throw Error("faltan argumentos");
        return req[i];
    };

    if (cmd == "info") {
        ch.send(Msg::Ok, {host_name(), os_name(), arch_name()});
    } else if (cmd == "install" || cmd == "push") {
        apps.get(arg(1), cmd == "push")->sync(ch, arg(2), cmd == "install");
    } else if (cmd == "set-exe") {
        apps.get(arg(1), true)->set_exe(arg(2));
        ch.send(Msg::Ok);
    } else if (cmd == "start") {
        auto app = apps.get(arg(1), true);
        auto [env, args] = launch_args(req);
        ch.send(Msg::Ok, {std::to_string(app->start(arg(2), args, env))});
    } else if (cmd == "exec") {
        auto [env, args] = launch_args(req);
        apps.get(arg(1), true)->exec(ch, arg(2), args, env);
    } else if (cmd == "path") {
        ch.send(Msg::Ok, {apps.get(arg(1), true)->files_dir()});
    } else if (cmd == "forward") {
        forward(ch, parse_host_port("x:" + arg(1), 0).second);
    } else if (cmd == "stop") {
        ch.send(Msg::Ok, {apps.get(arg(1), true)->stop() ? "1" : "0"});
    } else if (cmd == "uninstall") {
        apps.get(arg(1), true)->uninstall();
        ch.send(Msg::Ok);
    } else if (cmd == "logs") {
        apps.get(arg(1), true)->logs(ch, arg(2) == "1");
    } else if (cmd == "apps") {
        std::vector<std::string> out;
        for (auto& a : apps.installed()) {
            out.push_back(a->id);
            out.push_back(a->status());
        }
        ch.send(Msg::Ok, out);
    } else {
        throw Error("comando desconocido: actualiza ddbd en este equipo");
    }
}

static void serve_client(Socket sock, const std::string& ip, const Identity& id, Apps& apps) {
    std::unique_ptr<Channel> ch;
    try {
        ch = Channel::session(std::move(sock), true, id, [](const std::string& fp) { return g_peers.contains(fp); });
    } catch (const std::exception&) {
        printf("rechazada: %s (no emparejada o conexion invalida)\n", ip.c_str());
        return;
    }
    try {
        handle_request(*ch, apps);
    } catch (const std::exception& e) {
        try { ch->send(Msg::Error, {e.what()}); } catch (...) {}
    }
    ch->finish();
}

static int run_agent(const Options& opt) {
    if (is_elevated() && !opt.allow_admin)
        throw Error("ddbd ejecuta lo que le manden: no lo corras como root/administrador (o usa --allow-admin)");
    Identity id = Identity::load_or_create("agent");
    uint16_t port = 0;
    Socket srv = Socket::listen(opt.port, &port);
    write_file(config_dir() / "port", std::to_string(port));
    std::unique_ptr<Announcer> ann;
    if (opt.mdns) ann = std::make_unique<Announcer>(DDB_SERVICE, port, id.fingerprint);

    std::signal(SIGINT, [](int) { g_stop = true; });
    std::signal(SIGTERM, [](int) { g_stop = true; });
    static Apps apps;  // los hilos de clientes pueden seguir vivos al salir
    printf("ddbd en %s (%s-%s), puerto %u\n", host_name().c_str(), os_name(), arch_name(), port);
    if (!watch_debug_output([](unsigned long pid, const std::string& text) { apps.debug_output(pid, text); }))
        printf("aviso: otro programa (¿DebugView?) ya captura OutputDebugString; esos mensajes no van a llegar a ddb\n");
    if (g_peers.all().empty()) printf("Todavia no hay computadoras autorizadas: ejecuta \"ddbd pair\"\n");

    while (!g_stop) {
        if (!srv.wait_readable(300)) continue;
        std::string ip;
        Socket c = srv.accept(&ip);
        if (!c.valid()) continue;
        if (!opt.allow_public && !is_private_ipv4(ip)) {
            printf("rechazada: %s (IP publica)\n", ip.c_str());
            continue;
        }
        if (g_clients >= 32) continue;
        ++g_clients;
        std::thread([s = std::move(c), ip, &id]() mutable {
            serve_client(std::move(s), ip, id, apps);
            --g_clients;
        }).detach();
    }
    printf("\nCerrando apps...\n");
    ann.reset();
    apps.stop_all();
    std::_Exit(0);
}

static int run_pair(const Options& opt) {
    Identity id = Identity::load_or_create("agent");
    std::string saved = read_file(config_dir() / "port");
    std::string agent_port = saved.empty() ? std::to_string(opt.port) : saved;
    uint16_t port = 0;
    Socket srv = Socket::listen(0, &port);
    std::string code = random_code();

    printf("En la otra computadora ejecuta \"ddb pair\" e ingresa este codigo:\n\n    %s\n\n", code.c_str());
    for (auto& a : local_ipv4()) printf("Direccion: %s:%u\n", ip_string(a).c_str(), port);
    printf("Vence en 2 minutos.\n");
    std::unique_ptr<Announcer> ann;
    if (opt.mdns) ann = std::make_unique<Announcer>(DDB_PAIR_SERVICE, port, id.fingerprint);

    auto end = std::chrono::steady_clock::now() + std::chrono::minutes(2);
    // 3 intentos por codigo: un atacante activo tiene 3 en 1.000.000 y no puede seguir offline.
    for (int fails = 0; fails < 3 && std::chrono::steady_clock::now() < end;) {
        if (!srv.wait_readable(300)) continue;
        std::string ip;
        Socket c = srv.accept(&ip);
        if (!c.valid() || (!opt.allow_public && !is_private_ipv4(ip))) continue;
        try {
            auto ch = Channel::pairing(std::move(c), true, code);
            auto v = ch->expect(Msg::Request);  // huella, nombre
            if (v.size() != 2 || v[0].size() != 64 || v[0].find_first_not_of("0123456789abcdef") != std::string::npos)
                throw Error("datos invalidos");
            Peer p;
            p.fingerprint = v[0];
            p.name = printable(v[1]);
            g_peers.put(p);
            ch->send(Msg::Ok, {id.fingerprint, host_name(), os_name(), agent_port});
            printf("\nEmparejado con %s (%s)\n", p.name.c_str(), ip.c_str());
            return 0;
        } catch (const std::exception&) {
            ++fails;
            printf("Intento fallido desde %s (%d de 3)\n", ip.c_str(), fails);
        }
    }
    printf("Emparejamiento cancelado. Ejecuta \"ddbd pair\" para generar otro codigo.\n");
    return 1;
}

int main(int argc, char** argv) {
    setup_console();
    try {
        net_init();
        Options opt;
        std::vector<std::string> pos;
        auto args = utf8_args(argc, argv);
        for (size_t i = 0; i < args.size(); ++i) {
            const std::string& a = args[i];
            if (a == "--port" && i + 1 < args.size()) opt.port = parse_host_port("x:" + args[++i], 0).second;
            else if (a == "--no-mdns") opt.mdns = false;
            else if (a == "--allow-public") opt.allow_public = true;
            else if (a == "--allow-admin") opt.allow_admin = true;
            else if (a == "-h" || a == "--help") { std::cout << kUsage; return 0; }
            else if (a[0] == '-') throw Error("opcion desconocida: " + a);
            else pos.push_back(a);
        }
        if (pos.empty()) return run_agent(opt);
        if (pos[0] == "pair") return run_pair(opt);
        if (pos[0] == "peers") {
            for (auto& p : g_peers.all()) printf("%-24s %s\n", p.name.c_str(), p.fingerprint.substr(0, 16).c_str());
            return 0;
        }
        if (pos[0] == "revoke" && pos.size() == 2) {
            if (!g_peers.remove(pos[1])) throw Error("no hay ninguna computadora \"" + pos[1] + "\"");
            printf("Autorizacion quitada.\n");
            return 0;
        }
        if (pos[0] == "autostart" && pos.size() == 2 && (pos[1] == "on" || pos[1] == "off")) {
            std::string where = set_autostart(pos[1] == "on");
            printf("%s: %s\n", pos[1] == "on" ? "Activado desde el proximo inicio de sesion" : "Desactivado", where.c_str());
            return 0;
        }
        std::cerr << kUsage;
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
