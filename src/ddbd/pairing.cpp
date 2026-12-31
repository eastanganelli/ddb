#include "pairing.h"

#include <chrono>
#include <memory>

#include "../common/channel.h"
#include "../common/discovery.h"
#include "../common/util.h"

std::optional<Peer> pair_once(const PairOptions& opt, TrustStore& peers, const std::atomic<bool>& cancel,
                              const std::function<void(const PairOffer&)>& on_offer,
                              const std::function<void(const std::string& ip, int fails)>& on_fail) {
    Identity id = Identity::load_or_create("agent");
    uint16_t port = 0;
    Socket srv = Socket::listen(0, &port);
    PairOffer offer{random_code(), {}};
    for (auto& a : local_ipv4()) offer.addresses.push_back(ip_string(a) + ":" + std::to_string(port));
    std::unique_ptr<Announcer> ann;
    if (opt.mdns) ann = std::make_unique<Announcer>(DDB_PAIR_SERVICE, port, id.fingerprint);
    on_offer(offer);

    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(kPairSeconds);
    // 3 intentos por codigo: un atacante activo tiene 3 en 1.000.000 y no puede seguir offline.
    for (int fails = 0; fails < kPairAttempts && !cancel && std::chrono::steady_clock::now() < end;) {
        if (!srv.wait_readable(300)) continue;
        std::string ip;
        Socket c = srv.accept(&ip);
        if (!c.valid() || (!opt.allow_public && !is_private_ipv4(ip))) continue;
        try {
            auto ch = Channel::pairing(std::move(c), true, offer.code);
            auto v = ch->expect(Msg::Request);  // huella, nombre
            if (v.size() != 2 || v[0].size() != 64 || v[0].find_first_not_of("0123456789abcdef") != std::string::npos)
                throw Error("datos invalidos");
            if (cancel) break;
            Peer p;
            p.fingerprint = v[0];
            p.name = printable(v[1]);
            peers.put(p);
            ch->send(Msg::Ok, {id.fingerprint, host_name(), os_name(), std::to_string(opt.agent_port)});
            p.host = ip;
            return p;
        } catch (const std::exception&) {
            on_fail(ip, ++fails);
        }
    }
    return std::nullopt;
}
