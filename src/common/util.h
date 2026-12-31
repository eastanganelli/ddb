#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Todas las cadenas del programa son UTF-8; las rutas nativas solo existen como fs::path.
fs::path to_path(const std::string& utf8);
std::string to_utf8(const fs::path& p);

std::vector<std::string> utf8_args(int argc, char** argv);
void setup_console();
bool interactive_console();                  // hay una persona delante: teclado y pantalla son una terminal

fs::path config_dir();                       // $DDB_HOME, ~/.ddb o %LOCALAPPDATA%\ddb
fs::path executable_path();
std::string host_name();
const char* os_name();
const char* arch_name();
bool is_elevated();                          // root / administrador elevado

#ifdef _WIN32
std::string win_error(unsigned long code);
std::wstring command_line(const fs::path& exe, const std::vector<std::string>& args);  // para CreateProcessW
#endif

std::string read_file(const fs::path& p);    // "" si no existe
void write_file(const fs::path& p, const std::string& data, bool secret = false);  // atomico

void create_file_once(const fs::path& p, const std::string& data);  // privado; si ya existe, no lo toca

std::string sha256_hex(const void* data, size_t size);
std::string sha256_file(const fs::path& p, uint64_t* size = nullptr);

std::vector<std::string> split(const std::string& s, char sep);
bool is_valid_app_id(const std::string& id);
// Ruta relativa con '/', sin "..", sin raiz y sin nombres especiales de Windows.
bool is_safe_relative(const std::string& rel);
// Quita caracteres de control de texto recibido por la red antes de mostrarlo o guardarlo.
std::string printable(const std::string& s, size_t max = 64);
