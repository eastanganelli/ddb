#include "discovery.h"

#include <chrono>
#include <cstring>
#include <map>

#include "net.h"
#include "util.h"
#ifndef _WIN32
#include <fcntl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>
#endif
extern "C" {
#include "mdns.h"
}

using Clock = std::chrono::steady_clock;

static mdns_string_t mstr(const std::string& s) { return {s.data(), s.size()}; }
static bool wait_sock(int s, int ms) {
    fd_set f;
    FD_ZERO(&f);
    FD_SET(s, &f);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select(s + 1, &f, nullptr, nullptr, &tv) > 0;
}

// ---------- cliente ----------

namespace {
struct Query {
    std::string service;
    std::map<std::string, Found> by_instance;  // clave: instancia + IP de origen
};
}  // namespace

static int on_answer(int, const struct sockaddr* from, size_t, mdns_entry_type_t, uint16_t, uint16_t rtype, uint16_t,
                     uint32_t, const void* data, size_t size, size_t name_offset, size_t, size_t rec_offset,
                     size_t rec_length, void* user) {
    auto& q = *(Query*)user;
    if (from->sa_family != AF_INET || (rtype != MDNS_RECORDTYPE_SRV && rtype != MDNS_RECORDTYPE_TXT)) return 0;
    char nb[256], tmp[256];
    size_t off = name_offset;
    mdns_string_t n = mdns_string_extract(data, size, &off, nb, sizeof nb);
    std::string inst(n.str, n.length);
    std::string suffix = "." + q.service;
    if (inst.size() <= suffix.size() || inst.compare(inst.size() - suffix.size(), suffix.size(), suffix) != 0) return 0;

    std::string ip = ip_string(*(const sockaddr_in*)from);
    Found& f = q.by_instance[inst + "|" + ip];
    f.host = ip;
    if (rtype == MDNS_RECORDTYPE_SRV) {
        f.port = mdns_record_parse_srv(data, size, rec_offset, rec_length, tmp, sizeof tmp).port;
    } else {
        mdns_record_txt_t txt[8];
        size_t c = mdns_record_parse_txt(data, size, rec_offset, rec_length, txt, 8);
        for (size_t i = 0; i < c; ++i) {
            std::string k(txt[i].key.str, txt[i].key.length);
            std::string v = printable(std::string(txt[i].value.str, txt[i].value.length));
            if (k == "name") f.name = v;
            else if (k == "os") f.os = v;
            else if (k == "id") f.id = v;
        }
    }
    return 0;
}

std::vector<Found> discover(const std::string& service, int wait_ms) {
    std::vector<int> socks;
    for (auto a : local_ipv4()) {  // un socket por interfaz para que la consulta salga por todas
        a.sin_port = 0;
        int s = mdns_socket_open_ipv4(&a);
        if (s >= 0) socks.push_back(s);
    }
    Query q{service, {}};
    alignas(4) char buf[2048];
    auto start = Clock::now(), resend = start;
    for (;;) {
        auto now = Clock::now();
        if (now - start >= std::chrono::milliseconds(wait_ms)) break;
        if (now >= resend) {  // UDP se pierde: se repite cada 500 ms
            for (int s : socks) mdns_query_send(s, MDNS_RECORDTYPE_PTR, service.data(), service.size(), buf, sizeof buf, 0);
            resend = now + std::chrono::milliseconds(500);
        }
        for (int s : socks)
            if (wait_sock(s, 20)) mdns_query_recv(s, buf, sizeof buf, on_answer, &q, 0);
        if (socks.empty()) break;
    }
    for (int s : socks) mdns_socket_close(s);

    std::vector<Found> out;
    std::map<std::string, bool> seen;  // el mismo equipo puede responder por varias interfaces
    for (auto& [k, f] : q.by_instance) {
        if (!f.port || f.id.empty() || seen[f.id + ":" + std::to_string(f.port)]) continue;
        seen[f.id + ":" + std::to_string(f.port)] = true;
        out.push_back(f);
    }
    return out;
}

// ---------- agente ----------

namespace {
struct Service {
    std::string *service, *instance, *host, *name, *id;
    std::string os = os_name();
    uint16_t port;
};
}  // namespace

static int on_question(int sock, const struct sockaddr* from, size_t addrlen, mdns_entry_type_t entry, uint16_t qid,
                       uint16_t rtype, uint16_t rclass, uint32_t, const void* data, size_t size, size_t name_offset,
                       size_t, size_t, size_t, void* user) {
    auto& s = *(Service*)user;
    if (entry != MDNS_ENTRYTYPE_QUESTION || (rtype != MDNS_RECORDTYPE_PTR && rtype != MDNS_RECORDTYPE_ANY)) return 0;
    char nb[256];
    alignas(4) char out[1024];
    size_t off = name_offset;
    mdns_string_t n = mdns_string_extract(data, size, &off, nb, sizeof nb);
    if (std::string(n.str, n.length) != *s.service) return 0;

    auto rec = [](const std::string& name, mdns_record_type_t t) {
        mdns_record_t r;
        memset(&r, 0, sizeof r);
        r.name = mstr(name);
        r.type = t;
        return r;
    };
    mdns_record_t ptr = rec(*s.service, MDNS_RECORDTYPE_PTR);
    ptr.data.ptr.name = mstr(*s.instance);
    mdns_record_t extra[4];
    extra[0] = rec(*s.instance, MDNS_RECORDTYPE_SRV);
    extra[0].data.srv.name = mstr(*s.host);
    extra[0].data.srv.port = s.port;
    const std::string* kv[3] = {s.id, s.name, &s.os};
    const char* keys[3] = {"id", "name", "os"};
    for (int i = 0; i < 3; ++i) {
        extra[i + 1] = rec(*s.instance, MDNS_RECORDTYPE_TXT);
        extra[i + 1].data.txt.key = {keys[i], strlen(keys[i])};
        extra[i + 1].data.txt.value = mstr(*kv[i]);
    }
    if (rclass & MDNS_UNICAST_RESPONSE)
        mdns_query_answer_unicast(sock, from, addrlen, out, sizeof out, qid, (mdns_record_type_t)rtype, n.str, n.length,
                                  ptr, nullptr, 0, extra, 4);
    else
        mdns_query_answer_multicast(sock, out, sizeof out, ptr, nullptr, 0, extra, 4);
    return 0;
}

Announcer::Announcer(std::string service, uint16_t port, std::string fingerprint)
    : service_(std::move(service)), name_(host_name()), id_(fingerprint.substr(0, 16)), port_(port) {
    // La etiqueta DNS usa la huella: el nombre visible va en TXT y puede tener cualquier caracter.
    instance_ = id_ + "." + service_;
    host_ = "ddb-" + id_ + ".local.";
    thread_ = std::thread([this] { run(); });
}

Announcer::~Announcer() {
    stop_ = true;
    thread_.join();
}

void Announcer::run() {
    Service svc{&service_, &instance_, &host_, &name_, &id_, os_name(), port_};
    alignas(4) char buf[2048];
    while (!stop_) {
        sockaddr_in any{};
        any.sin_family = AF_INET;
        any.sin_addr.s_addr = htonl(INADDR_ANY);
        any.sin_port = htons(MDNS_PORT);
        int s = mdns_socket_open_ipv4(&any);
        if (s >= 0)
            for (auto& a : local_ipv4()) {  // unirse al grupo en cada interfaz, no solo en la de por defecto
                ip_mreq m{};
                m.imr_multiaddr.s_addr = htonl(0xE00000FB);
                m.imr_interface = a.sin_addr;
                setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&m, sizeof m);
            }
        // Reabrir cada 30 s cubre cambios de red (Wi-Fi que vuelve, VPN, suspension).
        auto until = Clock::now() + std::chrono::seconds(30);
        while (!stop_ && Clock::now() < until) {
            if (s < 0) std::this_thread::sleep_for(std::chrono::milliseconds(250));
            else if (wait_sock(s, 250)) mdns_socket_listen(s, buf, sizeof buf, on_question, &svc);
        }
        if (s >= 0) mdns_socket_close(s);
    }
}
