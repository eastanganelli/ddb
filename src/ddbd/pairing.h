#pragma once
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "../common/trust.h"

struct PairOptions {
    uint16_t agent_port;
    bool mdns, allow_public;
};

struct PairOffer {
    std::string code;
    std::vector<std::string> addresses;  // IP:PUERTO, para escribir en la otra computadora
};

constexpr int kPairSeconds = 120, kPairAttempts = 3;

// Ofrece un codigo y espera a una computadora. Vacio si vencio, se cancelo o se agotaron los intentos.
std::optional<Peer> pair_once(const PairOptions& opt, TrustStore& peers, const std::atomic<bool>& cancel,
                              const std::function<void(const PairOffer&)>& on_offer,
                              const std::function<void(const std::string& ip, int fails)>& on_fail);
