// Pruebas de seguridad. Uso: hostile <host> <puerto> <huella-del-agente>
// Con DDB_HOME de un cliente emparejado, manda pedidos que la CLI nunca mandaria.
#include <cstdio>
#include <iostream>

#include "../src/common/channel.h"
#include "../src/common/util.h"

static int fails = 0;
static void check(bool ok, const std::string& what) {
    printf("  %s %s\n", ok ? "ok  " : "FALLA", what.c_str());
    if (!ok) ++fails;
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    net_init();
    for (auto p : {"../x", "a/../../x", "/etc/passwd", "a//b", "", ".", "a\\..\\b", "a/", "a\nb"}) check(!is_safe_relative(p), std::string("ruta rechazada: ") + p);
    for (auto p : {"a", "a/b.dll", "carpeta con espacio/ñandú.txt", "..a/b..", ".oculto"}) check(is_safe_relative(p), std::string("ruta aceptada: ") + p);
    for (auto p : {"../x", "", ".x", "a/b", "a b", "NUL", "com1.x", "a."}) check(!is_valid_app_id(p), std::string("id rechazado: ") + p);

    std::string host = argv[1], fp = argv[3];
    uint16_t port = (uint16_t)atoi(argv[2]);
    Identity id = Identity::load_or_create("client");
    auto open = [&] { return Channel::session(Socket::connect(host, port, 3000), false, id, [&](auto& f) { return f == fp; }); };
    auto refused = [&](const std::vector<std::string>& req, const std::vector<std::vector<std::string>>& manifest, const char* what) {
        try {
            auto ch = open();
            ch->send(Msg::Request, req);
            for (auto& m : manifest) ch->send(Msg::Request, m);
            if (!manifest.empty()) ch->send(Msg::End);
            ch->expect(Msg::Ok);
            check(false, what);
        } catch (const std::exception& e) {
            check(std::string(e.what()).find("cerro") == std::string::npos, std::string(what) + " -> " + e.what());
        }
    };
    std::string sha(64, 'a');
    refused({"install", "evil", ""}, {{"../../authorized", "4", sha, "0"}}, "escape con ..");
    refused({"install", "evil", ""}, {{"/tmp/evil", "4", sha, "0"}}, "ruta absoluta");
    refused({"install", "../evil", ""}, {}, "id con ..");
    refused({"install", "evil", "../../.."}, {{"x", "4", sha, "0"}}, "subcarpeta con ..");
    refused({"install", "evil", ""}, {{"x", "99999999999999999999", sha, "0"}}, "tamano absurdo");
    refused({"start", "demo", "../../../../../bin/sh"}, {}, "iniciar algo fuera de la app");
    refused({"noexiste"}, {}, "comando desconocido");
    refused({"start"}, {}, "faltan argumentos");

    try {  // contenido que no coincide con el hash declarado
        auto ch = open();
        ch->send(Msg::Request, {"install", "evil", ""});
        ch->send(Msg::Request, {"x", "4", sha, "0"});
        ch->send(Msg::End);
        ch->expect(Msg::Ok);
        ch->expect(Msg::End);
        ch->send_data("hola", 4);
        ch->send(Msg::End);
        ch->expect(Msg::Ok);
        check(false, "hash falso");
    } catch (const std::exception& e) { check(true, std::string("hash falso -> ") + e.what()); }

    try {  // agente con otra huella: el cliente no debe seguir
        Channel::session(Socket::connect(host, port, 3000), false, id, [](auto&) { return false; });
        check(false, "agente impostor");
    } catch (const std::exception&) { check(true, "agente impostor rechazado"); }

    {  // basura en vez de TLS: el agente tiene que seguir vivo
        Socket s = Socket::connect(host, port, 3000);
        s.send("GET / HTTP/1.1\r\n\r\n", 18);
    }
    auto ch = open();
    ch->send(Msg::Request, {"info"});
    check(ch->expect(Msg::Ok).size() == 3, "el agente sigue respondiendo");
    return fails ? 1 : 0;
}
