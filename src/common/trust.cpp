#include "trust.h"

#include <algorithm>
#include <mutex>

#include "util.h"

// La interfaz del agente y sus conexiones usan la lista desde varios hilos.
static std::recursive_mutex g_store;
using Lock = std::lock_guard<std::recursive_mutex>;

std::vector<Peer> TrustStore::all() const {
    Lock l(g_store);
    std::vector<Peer> out;
    for (auto& line : split(read_file(config_dir() / file_), '\n')) {
        auto f = split(line, '\t');
        if (f.size() != 5 || f[0].size() != 64) continue;
        out.push_back({f[0], f[1], f[2], f[4], (uint16_t)atoi(f[3].c_str())});
    }
    return out;
}

void TrustStore::save(const std::vector<Peer>& v) const {
    std::string s;
    for (auto& p : v)
        s += p.fingerprint + '\t' + printable(p.name) + '\t' + printable(p.host) + '\t' + std::to_string(p.port) +
             '\t' + printable(p.os) + '\n';
    write_file(config_dir() / file_, s, true);
}

bool TrustStore::contains(const std::string& fp) const {
    for (auto& p : all()) if (p.fingerprint == fp) return true;
    return false;
}

void TrustStore::put(const Peer& p) {
    Lock l(g_store);
    auto v = all();
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Peer& x) { return x.fingerprint == p.fingerprint; }), v.end());
    v.push_back(p);
    save(v);
}

std::optional<Peer> TrustStore::find(const std::string& key) const {
    std::vector<Peer> hits;
    for (auto& p : all())
        if (p.name == key || (key.size() >= 6 && p.fingerprint.compare(0, key.size(), key) == 0)) hits.push_back(p);
    if (hits.size() > 1) throw Error("hay varios equipos \"" + key + "\": usa el comienzo de la huella");
    if (hits.empty()) return std::nullopt;
    return hits[0];
}

fs::file_time_type TrustStore::changed() const {
    std::error_code ec;
    auto t = fs::last_write_time(config_dir() / file_, ec);
    return ec ? fs::file_time_type{} : t;
}

bool TrustStore::remove(const std::string& key) {
    Lock l(g_store);
    auto hit = find(key);
    if (!hit) return false;
    auto v = all();
    v.erase(std::remove_if(v.begin(), v.end(), [&](const Peer& x) { return x.fingerprint == hit->fingerprint; }), v.end());
    save(v);
    return true;
}
