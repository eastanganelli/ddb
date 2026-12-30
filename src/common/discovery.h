#pragma once
#include <atomic>
#include <string>
#include <thread>
#include <vector>

#define DDB_SERVICE "_ddb._tcp.local."
#define DDB_PAIR_SERVICE "_ddb-pair._tcp.local."
constexpr uint16_t kDefaultPort = 47800;

// Lo anunciado por mDNS es solo una pista para ubicar el equipo: la identidad se verifica con TLS.
struct Found {
    std::string host, name, os, id;  // id = primeros 16 caracteres de la huella
    uint16_t port = 0;
};

std::vector<Found> discover(const std::string& service, int wait_ms = 1500);

class Announcer {
public:
    Announcer(std::string service, uint16_t port, std::string fingerprint);
    ~Announcer();

private:
    void run();
    std::string service_, instance_, host_, name_, id_;
    uint16_t port_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};
