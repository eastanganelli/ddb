#include "net.h"

#include <cstring>

#include "util.h"

#ifdef _WIN32
#include <iphlpapi.h>
#define poll WSAPoll
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <unistd.h>
#endif

void net_init() {
#ifdef _WIN32
    WSADATA d;
    if (WSAStartup(MAKEWORD(2, 2), &d) != 0) throw Error("no se pudo iniciar Winsock");
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
}

static void set_nonblocking(socket_t s, bool on) {
#ifdef _WIN32
    u_long v = on;
    ioctlsocket(s, FIONBIO, &v);
#else
    int f = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, on ? f | O_NONBLOCK : f & ~O_NONBLOCK);
#endif
}

// Las apps lanzadas por el agente no deben heredar sus sockets.
static void set_no_inherit(socket_t s) {
#ifdef _WIN32
    SetHandleInformation((HANDLE)s, HANDLE_FLAG_INHERIT, 0);
#else
    fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
}

void Socket::close() {
    if (!valid()) return;
#ifdef _WIN32
    closesocket(s_);
#else
    ::close(s_);
#endif
    s_ = INVALID_SOCKET;
}

void Socket::tune() const {
    int one = 1;
    setsockopt(s_, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
    setsockopt(s_, SOL_SOCKET, SO_KEEPALIVE, (const char*)&one, sizeof one);
    set_no_inherit(s_);
}

bool Socket::wait_readable(int timeout_ms) const {
    pollfd p{};
    p.fd = s_;
    p.events = POLLIN;
    return poll(&p, 1, timeout_ms) > 0;
}

int Socket::send(const void* data, size_t size) const {
    return (int)::send(s_, (const char*)data, (int)size, 0);
}

int Socket::recv(void* data, size_t size) const {
    return (int)::recv(s_, (char*)data, (int)size, 0);
}

void Socket::shutdown_write() const {
#ifdef _WIN32
    ::shutdown(s_, SD_SEND);
#else
    ::shutdown(s_, SHUT_WR);
#endif
}

int wait_two(const Socket* a, const Socket& b, bool b_read, bool b_write, int timeout_ms) {
    pollfd p[2]{};
    int n = 0, ia = -1, ib = -1;
    if (a) { p[n].fd = a->raw(); p[n].events = POLLIN; ia = n++; }
    if (b_read || b_write) {
        p[n].fd = b.raw();
        p[n].events = (short)((b_read ? POLLIN : 0) | (b_write ? POLLOUT : 0));
        ib = n++;
    }
    if (!n || poll(p, n, timeout_ms) <= 0) return 0;
    int r = ia >= 0 && p[ia].revents ? 1 : 0;
    if (ib >= 0) {  // un error o cierre se informa como "listo": lo resuelve el send/recv siguiente
        short bad = p[ib].revents & (POLLERR | POLLHUP | POLLNVAL);
        if (b_read && ((p[ib].revents & POLLIN) || bad)) r |= 2;
        if (b_write && ((p[ib].revents & POLLOUT) || bad)) r |= 4;
    }
    return r;
}

void Socket::set_blocking(bool on) const { set_nonblocking(s_, !on); }

bool Socket::would_block() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
#endif
}

std::pair<Socket, Socket> Socket::pair() {
#ifndef _WIN32
    int f[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, f) != 0) throw Error("no se pudo crear un canal interno");
    set_no_inherit(f[0]);
    set_no_inherit(f[1]);
    return {Socket(f[0]), Socket(f[1])};
#else
    uint16_t port = 0;
    Socket srv = listen(0, &port, true);
    Socket a = connect("127.0.0.1", port, 2000);
    sockaddr_in mine{}, theirs{};
    int n = sizeof mine;
    getsockname(a.s_, (sockaddr*)&mine, &n);
    for (int i = 0; i < 5; ++i) {  // aceptar solo nuestra propia conexion, no la de otro proceso local
        Socket b = srv.accept(nullptr);
        n = sizeof theirs;
        if (b.valid() && getpeername(b.s_, (sockaddr*)&theirs, &n) == 0 && theirs.sin_port == mine.sin_port)
            return {std::move(a), std::move(b)};
    }
    throw Error("no se pudo crear un canal interno");
#endif
}

Socket Socket::listen(uint16_t port, uint16_t* actual_port, bool loopback_only) {
    Socket s(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (!s.valid()) throw Error("no se pudo crear el socket");
    set_no_inherit(s.s_);
    int one = 1;
#ifdef _WIN32  // en Windows SO_REUSEADDR permitiria que otro proceso robe el puerto
    setsockopt(s.s_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&one, sizeof one);
#else
    setsockopt(s.s_, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(loopback_only ? INADDR_LOOPBACK : INADDR_ANY);
    a.sin_port = htons(port);
    if (::bind(s.s_, (sockaddr*)&a, sizeof a) != 0)
        throw Error("el puerto " + std::to_string(port) + " esta ocupado");
    if (::listen(s.s_, 16) != 0) throw Error("no se pudo escuchar en el puerto");
    socklen_t n = sizeof a;
    getsockname(s.s_, (sockaddr*)&a, &n);
    if (actual_port) *actual_port = ntohs(a.sin_port);
    return s;
}

Socket Socket::accept(std::string* peer_ip) const {
    sockaddr_in a{};
    socklen_t n = sizeof a;
    Socket c(::accept(s_, (sockaddr*)&a, &n));
    if (c.valid()) {
        c.tune();
        if (peer_ip) *peer_ip = ip_string(a);
    }
    return c;
}

Socket Socket::connect(const std::string& host, uint16_t port, int timeout_ms) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
        throw Error("no se pudo resolver " + host);
    Socket s(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    set_nonblocking(s.s_, true);
    int rc = ::connect(s.s_, res->ai_addr, (socklen_t)res->ai_addrlen);
    freeaddrinfo(res);
    if (rc != 0) {
        pollfd p{};
        p.fd = s.s_;
        p.events = POLLOUT;
        int err = 0;
        socklen_t n = sizeof err;
        if (poll(&p, 1, timeout_ms) <= 0 ||
            getsockopt(s.s_, SOL_SOCKET, SO_ERROR, (char*)&err, &n) != 0 || err != 0)
            throw Error("no responde " + host + ":" + std::to_string(port));
    }
    set_nonblocking(s.s_, false);
    s.tune();
    return s;
}

std::string ip_string(const sockaddr_in& a) {
    char b[INET_ADDRSTRLEN] = {0};
    inet_ntop(AF_INET, (void*)&a.sin_addr, b, sizeof b);
    return b;
}

bool is_private_ipv4(const std::string& ip) {
    in_addr a{};
    if (inet_pton(AF_INET, ip.c_str(), &a) != 1) return false;
    uint32_t v = ntohl(a.s_addr);
    auto in = [v](uint32_t net, int bits) { return (v >> (32 - bits)) == (net >> (32 - bits)); };
    return in(0x0A000000, 8) || in(0xAC100000, 12) || in(0xC0A80000, 16) || in(0x7F000000, 8) ||
           in(0xA9FE0000, 16) || in(0x64400000, 10);  // la ultima (100.64/10) la usan VPN tipo Tailscale
}

std::vector<sockaddr_in> local_ipv4() {
    std::vector<sockaddr_in> out;
#ifdef _WIN32
    ULONG size = 32 * 1024;
    std::vector<char> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && rc == ERROR_BUFFER_OVERFLOW; ++i) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST, nullptr,
                                  (IP_ADAPTER_ADDRESSES*)buf.data(), &size);
    }
    if (rc != NO_ERROR) return out;
    for (auto* ad = (IP_ADAPTER_ADDRESSES*)buf.data(); ad; ad = ad->Next) {
        if (ad->OperStatus != IfOperStatusUp || ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* u = ad->FirstUnicastAddress; u; u = u->Next)
            if (u->Address.lpSockaddr->sa_family == AF_INET)
                out.push_back(*(sockaddr_in*)u->Address.lpSockaddr);
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (auto* i = list; i; i = i->ifa_next)
        if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) &&
            !(i->ifa_flags & IFF_LOOPBACK))
            out.push_back(*(sockaddr_in*)i->ifa_addr);
    freeifaddrs(list);
#endif
    return out;
}

std::pair<std::string, uint16_t> parse_host_port(const std::string& s, uint16_t default_port) {
    size_t c = s.rfind(':');
    if (c == std::string::npos) {
        if (!default_port) throw Error("falta el puerto: usa IP:PUERTO");
        return {s, default_port};
    }
    std::string p = s.substr(c + 1);
    int v = p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos ? 0 : std::stoi(p);
    if (v < 1 || v > 65535) throw Error("puerto invalido: " + p);
    return {s.substr(0, c), (uint16_t)v};
}
