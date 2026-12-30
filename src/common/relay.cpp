#include "relay.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

#include "util.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#define read _read
#define write _write
#else
#include <unistd.h>
#endif

static void send_all(const Socket& s, const char* d, size_t n) {
    while (n) {
        int r = s.send(d, n);
        if (r <= 0) throw Error("se cerro la conexion local");
        d += r;
        n -= (size_t)r;
    }
}

// Un solo hilo atiende los dos sentidos y nunca se bloquea escribiendo al lado local: si ese proceso
// no lee, se acumula aca. El otro extremo no manda mas de kWindow sin confirmar, y se confirma recien
// al entregar, asi que la memoria queda acotada y ninguna de las dos puntas puede trabar a la otra.
static constexpr size_t kWindow = 128 * 1024;

void relay(Channel& ch, Socket& local, bool agent_side) {
    ch.set_read_timeout(60000);  // corre solo dentro de una trama ya empezada
    local.set_blocking(false);
    std::vector<char> buf(32 * 1024);
    std::string pending;
    size_t in_flight = 0;
    bool local_open = true, writable = true, remote_done = false;
    auto ack = [&](size_t n) { if (n && !remote_done) ch.send(Msg::Ok, {std::to_string(n)}); };

    for (;;) {
        if (remote_done && pending.empty() && writable) {
            local.shutdown_write();
            writable = false;
        }
        int r = ch.wait_with(local, local_open && in_flight < kWindow, !pending.empty());
        if (r & 4) {
            int n = local.send(pending.data(), pending.size());
            if (n > 0) {
                pending.erase(0, (size_t)n);
                ack((size_t)n);
            } else if (!Socket::would_block()) {  // dejo de leer, pero puede tener algo por decir
                writable = false;
                size_t dropped = pending.size();
                pending.clear();
                ack(dropped);
            }
        }
        if (r & 1) {
            Frame f = ch.recv();
            if (f.type == Msg::Data) {
                if (pending.size() + f.raw.size() > 2 * kWindow) throw Error("el otro extremo no respeta el control de flujo");
                if (writable) pending += f.raw;
                else ack(f.raw.size());
            } else if (f.type == Msg::Ok) {
                auto v = f.fields();
                size_t n = v.empty() ? 0 : std::strtoul(v[0].c_str(), nullptr, 10);
                in_flight -= std::min(n, in_flight);
            } else if (f.type == Msg::End) {
                remote_done = true;
                if (!agent_side) {  // ultimo tramo: ya no llega nada mas por el canal
                    local.set_blocking(true);
                    try { send_all(local, pending.data(), pending.size()); } catch (const Error&) {}
                    local.shutdown_write();
                    return;
                }
            } else {
                throw Error("mensaje inesperado en el tunel");
            }
        }
        if (r & 2) {
            int n = local.recv(buf.data(), buf.size());
            if (n > 0) {
                ch.send_data(buf.data(), (size_t)n);
                in_flight += (size_t)n;
            } else if (n == 0 || !Socket::would_block()) {
                local_open = false;
                ch.send(Msg::End);
                if (agent_side) return;
            }
        }
    }
}

Socket stdio_socket(std::thread& writer) {
#ifdef _WIN32
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
#endif
    auto p = Socket::pair();
    auto inner = std::make_shared<Socket>(std::move(p.second));
    std::thread([inner] {
        char b[16 * 1024];
        for (;;) {
            int n = (int)read(0, b, sizeof b);
            if (n <= 0) break;
            try { send_all(*inner, b, (size_t)n); } catch (const Error&) { return; }
        }
        inner->shutdown_write();
    }).detach();
    writer = std::thread([inner] {
        char b[16 * 1024];
        int n;
        while ((n = inner->recv(b, sizeof b)) > 0)
            for (int off = 0; off < n;) {
                int w = (int)write(1, b + off, (unsigned)(n - off));
                if (w <= 0) return;
                off += w;
            }
    });
    return std::move(p.first);
}
