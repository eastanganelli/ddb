#include "util.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include "mbedtls/sha256.h"

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#ifdef _WIN32
static std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
static std::string narrow(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
fs::path to_path(const std::string& utf8) { return fs::path(widen(utf8)); }
std::string to_utf8(const fs::path& p) {
    std::string s = narrow(p.wstring());
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}
#else
fs::path to_path(const std::string& utf8) { return fs::path(utf8); }
std::string to_utf8(const fs::path& p) { return p.string(); }
#endif

std::vector<std::string> utf8_args(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    (void)argc; (void)argv;
    int n = 0;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i < n; ++i) out.push_back(narrow(w[i]));
    LocalFree(w);
#else
    for (int i = 1; i < argc; ++i) out.emplace_back(argv[i]);
#endif
    return out;
}

void setup_console() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    setvbuf(stdout, nullptr, _IONBF, 0);
}

bool interactive_console() {
#ifdef _WIN32
    DWORD m;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &m) && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &m);
#else
    const char* term = std::getenv("TERM");
    return isatty(0) && isatty(1) && term && *term && std::strcmp(term, "dumb") != 0;
#endif
}

fs::path config_dir() {
    fs::path dir;
#ifdef _WIN32
    if (const wchar_t* h = _wgetenv(L"DDB_HOME"); h && *h) dir = h;
    else if (const wchar_t* l = _wgetenv(L"LOCALAPPDATA"); l && *l) dir = fs::path(l) / L"ddb";
    else throw Error("no se encontro %LOCALAPPDATA%");
    fs::create_directories(dir);
#else
    if (const char* h = std::getenv("DDB_HOME"); h && *h) dir = h;
    else if (const char* l = std::getenv("HOME"); l && *l) dir = fs::path(l) / ".ddb";
    else throw Error("no se encontro $HOME");
    if (!fs::exists(dir)) {
        fs::create_directories(dir);
        fs::permissions(dir, fs::perms::owner_all);
    }
#endif
    return fs::absolute(dir);
}

fs::path executable_path() {
#ifdef _WIN32
    wchar_t buf[4096];
    DWORD n = GetModuleFileNameW(nullptr, buf, 4096);
    return fs::path(std::wstring(buf, n));
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t n = sizeof buf;
    if (_NSGetExecutablePath(buf, &n) != 0) throw Error("ruta del ejecutable demasiado larga");
    return fs::canonical(buf);
#else
    return fs::read_symlink("/proc/self/exe");
#endif
}

std::string host_name() {
#ifdef _WIN32
    wchar_t buf[256];
    DWORD n = 256;
    if (GetComputerNameExW(ComputerNameDnsHostname, buf, &n) && n) return printable(narrow({buf, n}));
    return "windows";
#else
    char buf[256] = {0};
    if (gethostname(buf, sizeof buf - 1) != 0 || !buf[0]) return "equipo";
    std::string s(buf);
    return printable(s.substr(0, s.find('.')));
#endif
}

const char* os_name() {
#ifdef _WIN32
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

const char* arch_name() {
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x64";
#else
    return "?";
#endif
}

bool is_elevated() {
#ifdef _WIN32
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    bool ok = GetTokenInformation(token, TokenElevation, &e, sizeof e, &n);
    CloseHandle(token);
    return ok && e.TokenIsElevated;
#else
    return geteuid() == 0;
#endif
}

#ifdef _WIN32
std::string win_error(unsigned long code) {
    wchar_t* w = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, (LPWSTR)&w, 0, nullptr);
    std::string s = n ? to_utf8(fs::path(std::wstring(w, n))) : "";
    LocalFree(w);
    return printable(s, 300) + " [" + std::to_string(code) + "]";
}

// Reglas de comillas de CommandLineToArgvW.
static void append_arg(std::wstring& cmd, const std::wstring& a) {
    if (!cmd.empty()) cmd += L' ';
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        cmd += a;
        return;
    }
    cmd += L'"';
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        cmd.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        cmd += c;
    }
    cmd.append(slashes * 2, L'\\');
    cmd += L'"';
}

std::wstring command_line(const fs::path& exe, const std::vector<std::string>& args) {
    std::wstring cmd;
    append_arg(cmd, exe.wstring());
    for (auto& a : args) append_arg(cmd, widen(a));
    return cmd;
}
#endif

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return "";
    return {std::istreambuf_iterator<char>(f), {}};
}

void write_file(const fs::path& p, const std::string& data, bool secret) {
    fs::path tmp = p;
    tmp += ".tmp";
#ifndef _WIN32
    if (secret) {  // el archivo nace con 0600: nunca es legible para otros
        ::unlink(tmp.c_str());
        int fd = ::open(tmp.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        if (fd < 0) throw Error("no se pudo crear " + to_utf8(tmp));
        ::close(fd);
    }
#else
    (void)secret;  // %LOCALAPPDATA% ya hereda una ACL privada del usuario
#endif
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f.write(data.data(), (std::streamsize)data.size());
        f.flush();
        if (!f) throw Error("no se pudo escribir " + to_utf8(p));
    }
    fs::rename(tmp, p);
}

void create_file_once(const fs::path& p, const std::string& data) {
#ifdef _WIN32
    unsigned long pid = GetCurrentProcessId();
#else
    long pid = getpid();
#endif
    fs::path mine = p;
    mine += "." + std::to_string(pid);
    write_file(mine, data, true);
    std::error_code ec;
    fs::create_hard_link(mine, p, ec);  // atomico, y falla si p existe
    if (ec && !fs::exists(p)) fs::rename(mine, p);  // sistema de archivos sin enlaces duros
    fs::remove(mine, ec);
}

static std::string hex(const unsigned char* d, size_t n) {
    static const char* k = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) { s += k[d[i] >> 4]; s += k[d[i] & 15]; }
    return s;
}

std::string sha256_hex(const void* data, size_t size) {
    unsigned char out[32];
    mbedtls_sha256((const unsigned char*)data, size, out, 0);
    return hex(out, 32);
}

std::string sha256_file(const fs::path& p, uint64_t* size) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw Error("no se pudo leer " + to_utf8(p));
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    std::vector<char> buf(1 << 16);
    uint64_t total = 0;
    while (f) {
        f.read(buf.data(), (std::streamsize)buf.size());
        std::streamsize n = f.gcount();
        if (n > 0) mbedtls_sha256_update(&c, (unsigned char*)buf.data(), (size_t)n);
        total += (uint64_t)n;
    }
    unsigned char out[32];
    mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
    if (f.bad()) throw Error("error leyendo " + to_utf8(p));
    if (size) *size = total;
    return hex(out, 32);
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        size_t e = s.find(sep, start);
        out.push_back(s.substr(start, e - start));
        if (e == std::string::npos) return out;
        start = e + 1;
    }
}

static bool is_reserved_windows_name(const std::string& part) {
    std::string base = part.substr(0, part.find('.'));
    std::transform(base.begin(), base.end(), base.begin(), [](unsigned char c) { return (char)toupper(c); });
    while (!base.empty() && base.back() == ' ') base.pop_back();
    static const char* names[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
    for (auto n : names) if (base == n) return true;
    return base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) &&
           isdigit((unsigned char)base[3]);
}

bool is_valid_app_id(const std::string& id) {
    if (id.empty() || id.size() > 64 || !isalnum((unsigned char)id[0]) || id.back() == '.') return false;
    for (unsigned char c : id)
        if (!isalnum(c) && c != '.' && c != '-' && c != '_') return false;
    return !is_reserved_windows_name(id);
}

bool is_safe_relative(const std::string& rel) {
    if (rel.empty() || rel.size() > 1024) return false;
    for (unsigned char c : rel)
        if (c < 32 || c == 127 || c == '\\') return false;
    for (auto& part : split(rel, '/')) {
        if (part.empty() || part == "." || part == "..") return false;
#ifdef _WIN32
        if (part.find_first_of(":*?\"<>|") != std::string::npos) return false;
        if (part.back() == '.' || part.back() == ' ' || is_reserved_windows_name(part)) return false;
#endif
    }
    return true;
}

std::string printable(const std::string& s, size_t max) {
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= max) break;
        if (c >= 32 && c != 127) out += (char)c;
    }
    return out;
}
