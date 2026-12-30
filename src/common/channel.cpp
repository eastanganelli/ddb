#include "channel.h"

#include <cstring>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "mbedtls/entropy.h"
#include "mbedtls/error.h"
#include "mbedtls/pk.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "util.h"

static constexpr size_t kMaxFrame = 1 << 20;

static std::string tls_error(int rc) {
    char b[160];
    mbedtls_strerror(rc, b, sizeof b);
    return b;
}
static void check(int rc, const char* what) {
    if (rc != 0) throw Error(std::string(what) + ": " + tls_error(rc));
}

namespace {
struct Rng {
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    Rng() {
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
        check(mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char*)"ddb", 3), "RNG");
    }
    ~Rng() {
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);
    }
    Rng(const Rng&) = delete;
};
}  // namespace

std::string random_code() {
    Rng rng;
    uint32_t v;
    do check(mbedtls_ctr_drbg_random(&rng.drbg, (unsigned char*)&v, sizeof v), "RNG");
    while (v >= 4294000000u);  // rechazo: evita el sesgo del modulo
    char b[8];
    snprintf(b, sizeof b, "%06u", (unsigned)(v % 1000000));
    return b;
}

static std::string cert_fingerprint(const mbedtls_x509_crt* c) { return sha256_hex(c->raw.p, c->raw.len); }

Identity Identity::load_or_create(const std::string& name) {
    fs::path file = config_dir() / (name + ".pem");
    Identity id;
    id.pem = read_file(file);

    if (id.pem.empty()) {
        Rng rng;
        mbedtls_pk_context key;
        mbedtls_x509write_cert w;
        mbedtls_pk_init(&key);
        mbedtls_x509write_crt_init(&w);
        std::vector<unsigned char> buf(4096);
        unsigned char serial[16];
        check(mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)), "clave");
        check(mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, &rng.drbg), "clave");
        check(mbedtls_pk_write_key_pem(&key, buf.data(), buf.size()), "clave");
        std::string pem = (char*)buf.data();
        check(mbedtls_ctr_drbg_random(&rng.drbg, serial, sizeof serial), "RNG");
        serial[0] = (serial[0] & 0x7f) | 0x01;
        mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&w, &key);
        mbedtls_x509write_crt_set_issuer_key(&w, &key);
        check(mbedtls_x509write_crt_set_subject_name(&w, "CN=ddb"), "certificado");
        check(mbedtls_x509write_crt_set_issuer_name(&w, "CN=ddb"), "certificado");
        check(mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof serial), "certificado");
        check(mbedtls_x509write_crt_set_validity(&w, "20200101000000", "20991231235959"), "certificado");
        check(mbedtls_x509write_crt_pem(&w, buf.data(), buf.size(), mbedtls_ctr_drbg_random, &rng.drbg), "certificado");
        pem += (char*)buf.data();
        std::fill(buf.begin(), buf.end(), 0);
        mbedtls_x509write_crt_free(&w);
        mbedtls_pk_free(&key);
        // Si dos procesos arrancan juntos por primera vez, gana el primero y ambos usan su identidad.
        create_file_once(file, pem);
        id.pem = read_file(file);
    }
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int rc = mbedtls_x509_crt_parse(&crt, (const unsigned char*)id.pem.c_str(), id.pem.size() + 1);
    if (rc == 0) id.fingerprint = cert_fingerprint(&crt);
    mbedtls_x509_crt_free(&crt);
    check(rc, "certificado local danado");
    return id;
}

struct Channel::Tls {
    Rng rng;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    bool up = false;
    Tls() {
        mbedtls_ssl_config_init(&conf);
        mbedtls_ssl_init(&ssl);
        mbedtls_x509_crt_init(&cert);
        mbedtls_pk_init(&key);
    }
    ~Tls() {
        if (up) mbedtls_ssl_close_notify(&ssl);
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&conf);
        mbedtls_x509_crt_free(&cert);
        mbedtls_pk_free(&key);
    }
};

Channel::Channel(Socket s) : sock_(std::move(s)), tls_(std::make_unique<Tls>()) {}
Channel::~Channel() = default;

static void common_config(mbedtls_ssl_config* c, bool server, mbedtls_ctr_drbg_context* drbg, const int* suites) {
    check(mbedtls_ssl_config_defaults(c, server ? MBEDTLS_SSL_IS_SERVER : MBEDTLS_SSL_IS_CLIENT,
                                      MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT), "TLS");
    mbedtls_ssl_conf_rng(c, mbedtls_ctr_drbg_random, drbg);
    mbedtls_ssl_conf_min_tls_version(c, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(c, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_ciphersuites(c, suites);
}

std::unique_ptr<Channel> Channel::session(Socket s, bool server, const Identity& id, PeerCheck accept_peer) {
    static const int suites[] = {MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
                                 MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
                                 MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, 0};
    std::unique_ptr<Channel> ch(new Channel(std::move(s)));
    Tls& t = *ch->tls_;
    ch->accept_peer_ = std::move(accept_peer);
    common_config(&t.conf, server, &t.rng.drbg, suites);
    check(mbedtls_x509_crt_parse(&t.cert, (const unsigned char*)id.pem.c_str(), id.pem.size() + 1), "certificado");
    check(mbedtls_pk_parse_key(&t.key, (const unsigned char*)id.pem.c_str(), id.pem.size() + 1, nullptr, 0,
                               mbedtls_ctr_drbg_random, &t.rng.drbg), "clave");
    check(mbedtls_ssl_conf_own_cert(&t.conf, &t.cert, &t.key), "certificado");
    // No hay CA: lo que decide es la huella fijada al emparejar (accept_peer). mbedTLS exige
    // una cadena no vacia para REQUIRED, asi que se le pasa la propia y manda el callback.
    mbedtls_ssl_conf_ca_chain(&t.conf, &t.cert, nullptr);
    mbedtls_ssl_conf_cert_req_ca_list(&t.conf, MBEDTLS_SSL_CERT_REQ_CA_LIST_DISABLED);
    mbedtls_ssl_conf_authmode(&t.conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_verify(&t.conf, [](void* p, mbedtls_x509_crt* crt, int depth, uint32_t* flags) -> int {
        auto* self = (Channel*)p;
        bool ok = depth == 0 && self->accept_peer_(cert_fingerprint(crt));
        *flags = ok ? 0 : (uint32_t)MBEDTLS_X509_BADCERT_NOT_TRUSTED;
        return 0;
    }, ch.get());
    check(mbedtls_ssl_setup(&t.ssl, &t.conf), "TLS");
    if (!server) check(mbedtls_ssl_set_hostname(&t.ssl, nullptr), "TLS");
    ch->handshake();

    const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&t.ssl);
    if (!peer) throw Error("el otro extremo no presento certificado");
    ch->peer_fp_ = cert_fingerprint(peer);
    if (!ch->accept_peer_(ch->peer_fp_)) throw Error("equipo no emparejado");
    return ch;
}

std::unique_ptr<Channel> Channel::pairing(Socket s, bool server, const std::string& code) {
    static const int suites[] = {MBEDTLS_TLS_ECJPAKE_WITH_AES_128_CCM_8, 0};
    std::unique_ptr<Channel> ch(new Channel(std::move(s)));
    Tls& t = *ch->tls_;
    common_config(&t.conf, server, &t.rng.drbg, suites);
    // Sin certificados: la autenticacion mutua la da ECJPAKE con el codigo.
    mbedtls_ssl_conf_authmode(&t.conf, MBEDTLS_SSL_VERIFY_NONE);
    check(mbedtls_ssl_setup(&t.ssl, &t.conf), "TLS");
    if (!server) check(mbedtls_ssl_set_hostname(&t.ssl, nullptr), "TLS");
    check(mbedtls_ssl_set_hs_ecjpake_password(&t.ssl, (const unsigned char*)code.data(), code.size()), "TLS");
    ch->handshake();
    return ch;
}

void Channel::handshake() {
    mbedtls_ssl_set_bio(&tls_->ssl, this,
        [](void* p, const unsigned char* d, size_t n) -> int {
            int r = ((Channel*)p)->sock_.send(d, n);
            return r < 0 ? MBEDTLS_ERR_SSL_CONN_EOF : r;
        },
        [](void* p, unsigned char* d, size_t n) -> int {
            auto* c = (Channel*)p;
            if (!c->sock_.wait_readable(c->read_timeout_ms_)) return MBEDTLS_ERR_SSL_TIMEOUT;
            int r = c->sock_.recv(d, n);
            return r < 0 ? MBEDTLS_ERR_SSL_CONN_EOF : r;
        }, nullptr);
    check(mbedtls_ssl_handshake(&tls_->ssl), "conexion segura rechazada");
    tls_->up = true;
}

void Channel::write_all(const unsigned char* d, size_t n) {
    while (n) {
        int r = mbedtls_ssl_write(&tls_->ssl, d, n);
        if (r <= 0) throw Error("se corto la conexion al enviar");
        d += r;
        n -= (size_t)r;
    }
}

void Channel::read_exact(unsigned char* d, size_t n) {
    while (n) {
        int r = mbedtls_ssl_read(&tls_->ssl, d, n);
        if (r == MBEDTLS_ERR_SSL_TIMEOUT) throw Error("el otro equipo dejo de responder");
        if (r <= 0) throw Error("el otro equipo cerro la conexion");
        d += r;
        n -= (size_t)r;
    }
}

void Channel::finish() {
    if (tls_->up) mbedtls_ssl_close_notify(&tls_->ssl);
    tls_->up = false;
    sock_.shutdown_write();
    char b[4096];
    for (int i = 0; i < 1000 && sock_.wait_readable(2000) && sock_.recv(b, sizeof b) > 0; ++i) {}
}

bool Channel::readable(int timeout_ms) {
    return mbedtls_ssl_check_pending(&tls_->ssl) || sock_.wait_readable(timeout_ms);
}

int Channel::wait_with(const Socket& other, bool other_read, bool other_write) {
    if (mbedtls_ssl_check_pending(&tls_->ssl)) return 1 | wait_two(nullptr, other, other_read, other_write, 0);
    return wait_two(&sock_, other, other_read, other_write, -1);
}

static void put32(std::string& s, uint32_t v) {
    for (int i = 24; i >= 0; i -= 8) s += (char)(v >> i);
}
static uint32_t get32(const char* p) {
    auto* u = (const unsigned char*)p;
    return (uint32_t)u[0] << 24 | (uint32_t)u[1] << 16 | (uint32_t)u[2] << 8 | u[3];
}

void Channel::send_raw(Msg type, const char* data, size_t size) {
    if (size > kMaxFrame) throw Error("mensaje demasiado grande");
    std::string f;
    f.reserve(size + 5);
    put32(f, (uint32_t)size);
    f += (char)type;
    f.append(data, size);
    write_all((const unsigned char*)f.data(), f.size());
}

void Channel::send(Msg type, const std::vector<std::string>& fields) {
    std::string b;
    for (auto& s : fields) {
        put32(b, (uint32_t)s.size());
        b += s;
    }
    send_raw(type, b.data(), b.size());
}

void Channel::send_data(const void* data, size_t size) { send_raw(Msg::Data, (const char*)data, size); }

Frame Channel::recv() {
    unsigned char h[5];
    read_exact(h, 5);
    uint32_t n = get32((char*)h);
    if (n > kMaxFrame || h[4] < 1 || h[4] > 6) throw Error("mensaje invalido");
    Frame f{(Msg)h[4], std::string(n, '\0')};
    read_exact((unsigned char*)f.raw.data(), n);
    return f;
}

std::vector<std::string> Frame::fields() const {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < raw.size()) {
        if (raw.size() - i < 4) throw Error("mensaje invalido");
        uint32_t n = get32(raw.data() + i);
        i += 4;
        if (raw.size() - i < n) throw Error("mensaje invalido");
        out.push_back(raw.substr(i, n));
        i += n;
    }
    return out;
}

std::vector<std::string> Channel::expect(Msg type) {
    Frame f = recv();
    if (f.type == Msg::Error) {
        auto v = f.fields();
        throw Error(v.empty() ? "error remoto" : printable(v[0], 1000));
    }
    if (f.type != type) throw Error("respuesta inesperada");
    return f.fields();
}
