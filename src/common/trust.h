#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "util.h"

// Equipo emparejado. host/port/os solo los usa la CLI.
struct Peer {
    std::string fingerprint, name, host, os;
    uint16_t port = 0;
};

// Lista en texto (una linea por equipo). Se relee en cada uso: revocar tiene efecto inmediato.
class TrustStore {
public:
    explicit TrustStore(std::string file) : file_(std::move(file)) {}
    std::vector<Peer> all() const;
    bool contains(const std::string& fingerprint) const;
    void put(const Peer& p);
    // Por nombre exacto o prefijo de huella (minimo 6). Falla si es ambiguo.
    std::optional<Peer> find(const std::string& key) const;
    bool remove(const std::string& key);
    fs::file_time_type changed() const;  // para no releer la lista si nadie la toco

private:
    void save(const std::vector<Peer>& v) const;
    std::string file_;
};
