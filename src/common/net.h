#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
#else
#include <netinet/in.h>
#include <sys/socket.h>
using socket_t = int;
#define INVALID_SOCKET (-1)
#endif

void net_init();

// Socket TCP con dueno unico (RAII).
class Socket {
public:
    Socket() = default;
    explicit Socket(socket_t s) : s_(s) {}
    Socket(Socket&& o) noexcept : s_(std::exchange(o.s_, INVALID_SOCKET)) {}
    Socket& operator=(Socket&& o) noexcept { close(); s_ = std::exchange(o.s_, INVALID_SOCKET); return *this; }
    ~Socket() { close(); }

    bool valid() const { return s_ != INVALID_SOCKET; }
    void close();
    // Espera hasta timeout_ms (-1 = sin limite) a que haya algo para leer.
    bool wait_readable(int timeout_ms) const;
    // Devuelven bytes, 0 en cierre (recv) o -1 en error.
    int send(const void* data, size_t size) const;
    int recv(void* data, size_t size) const;

    void shutdown_write() const;
    void set_blocking(bool on) const;
    static bool would_block();  // sobre el ultimo error de send/recv
    socket_t raw() const { return s_; }

    // Par conectado dentro del mismo equipo.
    static std::pair<Socket, Socket> pair();
    static Socket listen(uint16_t port, uint16_t* actual_port, bool loopback_only = false);
    static Socket connect(const std::string& host, uint16_t port, int timeout_ms);
    Socket accept(std::string* peer_ip) const;

private:
    void tune() const;
    socket_t s_ = INVALID_SOCKET;
};

// Espera sobre dos sockets. Devuelve bits: 1 = a legible, 2 = b legible, 4 = b escribible, 0 = timeout.
int wait_two(const Socket* a, const Socket& b, bool b_read, bool b_write, int timeout_ms);

bool is_private_ipv4(const std::string& ip);
std::vector<sockaddr_in> local_ipv4();          // interfaces activas, sin loopback
std::string ip_string(const sockaddr_in& a);
std::pair<std::string, uint16_t> parse_host_port(const std::string& s, uint16_t default_port);
