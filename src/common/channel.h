#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "net.h"

// Clave EC P-256 + certificado autofirmado. La huella SHA-256 del certificado identifica al equipo.
struct Identity {
    std::string pem, fingerprint;  // pem: clave privada + certificado
    static Identity load_or_create(const std::string& name);  // "client" o "agent"
};

std::string random_code();  // 6 digitos uniformes

enum class Msg : uint8_t { Request = 1, Ok = 2, Error = 3, Data = 4, End = 5, Exit = 6 };

struct Frame {
    Msg type;
    std::string raw;                          // contenido de Data
    std::vector<std::string> fields() const;  // contenido de los demas tipos
};

// Conexion TLS 1.2 + tramas con longitud. Un hilo por canal.
class Channel {
public:
    // Sesion normal: TLS mutuo. accept_peer recibe la huella del otro extremo.
    using PeerCheck = std::function<bool(const std::string& fingerprint)>;
    static std::unique_ptr<Channel> session(Socket s, bool server, const Identity& id, PeerCheck accept_peer);
    // Emparejamiento: TLS con ECJPAKE; el codigo nunca viaja ni se puede atacar offline.
    static std::unique_ptr<Channel> pairing(Socket s, bool server, const std::string& code);
    ~Channel();

    const std::string& peer_fingerprint() const { return peer_fp_; }
    void set_read_timeout(int ms) { read_timeout_ms_ = ms; }  // -1 = sin limite

    void send(Msg type, const std::vector<std::string>& fields = {});
    void send_data(const void* data, size_t size);
    Frame recv();
    std::vector<std::string> expect(Msg type);  // convierte Msg::Error en excepcion
    // Cierra sin perder lo ultimo enviado: cerrar con datos sin leer provocaria un reset.
    void finish();
    bool readable(int timeout_ms);
    // Igual que wait_two, con el canal como primer socket.
    int wait_with(const Socket& other, bool other_read, bool other_write);

private:
    struct Tls;
    explicit Channel(Socket s);
    void handshake();
    void send_raw(Msg type, const char* data, size_t size);
    void write_all(const unsigned char* d, size_t n);
    void read_exact(unsigned char* d, size_t n);

    Socket sock_;
    std::unique_ptr<Tls> tls_;
    PeerCheck accept_peer_;
    std::string peer_fp_;
    int read_timeout_ms_ = 15000;
};
