#include "apps.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

#include "../common/relay.h"

static fs::path apps_dir() { return config_dir() / "apps"; }

App::App(std::string app_id) : id(std::move(app_id)), dir_(apps_dir() / id), files_(dir_ / "files") {}

bool App::installed() const { return fs::is_directory(files_); }

std::set<std::string> App::manifest() const {
    std::set<std::string> out;
    for (auto& l : split(read_file(dir_ / "manifest"), '\n'))
        if (is_safe_relative(l)) out.insert(l);
    return out;
}

void App::save_manifest(const std::set<std::string>& files) const {
    std::string s;
    for (auto& f : files) s += f + '\n';
    write_file(dir_ / "manifest", s);
}

std::shared_ptr<Process> App::process() {
    std::lock_guard<std::mutex> l(proc_m_);
    return proc_;
}

std::string App::status() {
    auto p = process();
    if (!p) return "detenida";
    if (p->running()) return "corriendo (pid " + std::to_string(p->pid()) + ")";
    return "termino con codigo " + std::to_string(p->exit_code());
}

bool App::running() {
    auto p = process();
    return p && p->running();
}

std::string App::log_tail(size_t max) const {
    std::ifstream f(dir_ / "log.txt", std::ios::binary | std::ios::ate);
    if (!f) return "";
    auto size = (uint64_t)f.tellg(), from = size > max ? size - max : 0;
    f.seekg((std::streamoff)from);
    std::string s((size_t)(size - from), '\0');
    f.read(s.data(), (std::streamsize)s.size());
    s.resize((size_t)std::max<std::streamsize>(f.gcount(), 0));
    if (from) s.erase(0, s.find('\n') + 1);  // si no hay ninguno, npos + 1 = 0: queda todo
    return s;
}

// En Windows un .exe recien cerrado (o el antivirus) puede retener el archivo un instante.
template <class F>
static void retry_locked(const std::string& what, F op) {
    std::error_code ec;
    for (int i = 0; i < 40; ++i) {
        ec.clear();
        op(ec);
        if (!ec) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    throw Error("no se pudo reemplazar " + what + ": archivo en uso o sin permiso");
}

namespace {
struct Entry {
    std::string path, sha;
    uint64_t size;
    bool exec;
};
struct Cleanup {
    fs::path p;
    ~Cleanup() { std::error_code ec; fs::remove_all(p, ec); }
};
}  // namespace

static uint64_t parse_size(const std::string& s) {
    if (s.empty() || s.size() > 15 || s.find_first_not_of("0123456789") != std::string::npos) throw Error("tamano invalido");
    return std::stoull(s);
}

void App::sync(Channel& ch, const std::string& subdir, bool prune) {
    std::lock_guard<std::mutex> l(op_);
    if (!subdir.empty() && !is_safe_relative(subdir)) throw Error("subcarpeta invalida");

    std::vector<Entry> entries;
    std::set<std::string> incoming;
    for (;;) {
        Frame f = ch.recv();
        if (f.type == Msg::End) break;
        auto v = f.fields();
        if (f.type != Msg::Request || v.size() != 4 || v[2].size() != 64) throw Error("manifiesto invalido");
        std::string rel = subdir.empty() ? v[0] : subdir + "/" + v[0];
        if (!is_safe_relative(rel)) throw Error("ruta no permitida en este sistema: " + printable(rel, 200));
        if (!incoming.insert(rel).second) throw Error("ruta repetida: " + rel);
        if (entries.size() >= 200000) throw Error("demasiados archivos");
        entries.push_back({rel, v[2], parse_size(v[1]), v[3] == "1"});
    }
    if (entries.empty()) throw Error("no hay archivos para instalar");

    std::vector<std::string> need;
    for (size_t i = 0; i < entries.size(); ++i) {
        std::error_code ec;
        fs::path dst = files_ / to_path(entries[i].path);
        bool same = fs::is_regular_file(dst, ec) && fs::file_size(dst, ec) == entries[i].size && sha256_file(dst) == entries[i].sha;
        if (!same) need.push_back(std::to_string(i));
    }

    Cleanup staging{dir_ / "staging"};
    fs::remove_all(staging.p);
    fs::create_directories(staging.p);
    // Los indices van en tandas para no superar el tamano maximo de trama.
    for (size_t i = 0; i < need.size(); i += 10000)
        ch.send(Msg::Ok, {need.begin() + (long)i, need.begin() + (long)std::min(need.size(), i + 10000)});
    ch.send(Msg::End);

    ch.set_read_timeout(60000);
    uint64_t bytes = 0;
    for (auto& n : need) {
        const Entry& e = entries[std::stoul(n)];
        fs::path tmp = staging.p / n;
        std::ofstream out(tmp, std::ios::binary);
        uint64_t got = 0;
        for (;;) {
            Frame f = ch.recv();
            if (f.type == Msg::End) break;
            if (f.type != Msg::Data) throw Error("transferencia cancelada");
            got += f.raw.size();
            if (got > e.size) throw Error("el archivo cambio durante la copia: " + e.path);
            out.write(f.raw.data(), (std::streamsize)f.raw.size());
        }
        out.close();
        if (!out) throw Error("no se pudo escribir (¿disco lleno?)");
        if (got != e.size || sha256_file(tmp) != e.sha) throw Error("el archivo cambio durante la copia: " + e.path);
        bytes += got;
    }

    // Desde aca se modifica la instalacion.
    std::set<std::string> old = manifest(), obsolete;
    if (prune) std::set_difference(old.begin(), old.end(), incoming.begin(), incoming.end(), std::inserter(obsolete, obsolete.end()));
    bool stopped = false;
    if (!need.empty() || !obsolete.empty()) stopped = stop();

    fs::create_directories(files_);
    for (auto& rel : obsolete) {
        fs::path p = files_ / to_path(rel);
        retry_locked(rel, [&](std::error_code& ec) { fs::remove(p, ec); });
        for (p = p.parent_path(); p != files_; p = p.parent_path()) {  // solo carpetas que quedaron vacias
            std::error_code ec;
            if (!fs::is_empty(p, ec) || ec || !fs::remove(p, ec)) break;
        }
    }
    for (auto& n : need) {
        const Entry& e = entries[std::stoul(n)];
        fs::path dst = files_ / to_path(e.path);
        fs::create_directories(dst.parent_path());
        if (e.exec) fs::permissions(staging.p / n, fs::perms::owner_all, fs::perm_options::add);
        retry_locked(e.path, [&](std::error_code& ec) { fs::rename(staging.p / n, dst, ec); });
    }
    if (!prune) incoming.insert(old.begin(), old.end());
    save_manifest(incoming);
    ch.send(Msg::Ok, {std::to_string(need.size()), std::to_string(bytes), std::to_string(obsolete.size()), stopped ? "1" : "0"});
}

void App::set_exe(const std::string& rel) {
    std::lock_guard<std::mutex> l(op_);
    if (!is_safe_relative(rel)) throw Error("ruta de ejecutable invalida");
    if (!fs::exists(files_ / to_path(rel))) throw Error("no existe " + rel + " dentro de la app");
    write_file(dir_ / "exe", rel);
}

#ifndef _WIN32
// Nombres con extension de biblioteca no son candidatos a ejecutable principal.
static bool looks_executable(const fs::path& p) {
    std::string ext = p.extension().string();
    if (ext == ".so" || ext == ".dylib" || ext == ".a" || p.filename() == "createdump") return false;
    if (p.filename().string().find(".so.") != std::string::npos) return false;
    char m[4] = {0};
    std::ifstream f(p, std::ios::binary);
    f.read(m, 4);
    std::string s(m, 4);
#ifdef __APPLE__
    return s == "\xCF\xFA\xED\xFE" || s == "\xCA\xFE\xBA\xBE" || s.compare(0, 2, "#!") == 0;
#else
    return s == "\x7F" "ELF" || s.compare(0, 2, "#!") == 0;
#endif
}
#endif

fs::path App::resolve_exe(std::string rel) const {
    if (rel.empty()) rel = read_file(dir_ / "exe");
    if (rel.empty()) {
        std::vector<std::string> c;
        for (auto& e : fs::directory_iterator(files_)) {
            fs::path p = e.path();
#ifdef _WIN32
            std::string ext = to_utf8(p.extension());
            if (e.is_regular_file() && (ext == ".exe" || ext == ".EXE") && p.filename() != L"createdump.exe") c.push_back(to_utf8(p.filename()));
#else
            if (e.is_directory() ? p.extension() == ".app" : looks_executable(p)) c.push_back(p.filename().string());
#endif
        }
        if (c.size() != 1) {
            std::string list;
            for (auto& s : c) list += (list.empty() ? "" : ", ") + s;
            throw Error(c.empty() ? "no encontre un ejecutable para este sistema: indica --exe <ruta>"
                                  : "hay varios ejecutables (" + list + "): indica --exe <ruta>");
        }
        rel = c[0];
    }
    if (!is_safe_relative(rel)) throw Error("ruta de ejecutable invalida");
    fs::path p = files_ / to_path(rel);
#ifndef _WIN32
    if (p.extension() == ".app") {  // el binario que declara Info.plist
        std::string plist = read_file(p / "Contents/Info.plist");
        size_t k = plist.find("<key>CFBundleExecutable</key>");
        size_t a = k == std::string::npos ? k : plist.find("<string>", k);
        size_t b = a == std::string::npos ? a : plist.find("</string>", a);
        std::string name = b == std::string::npos ? p.stem().string() : plist.substr(a + 8, b - a - 8);
        if (!is_safe_relative(name)) throw Error("Info.plist invalido");
        p = p / "Contents/MacOS" / name;
    }
#else
    if (p.extension() != L".exe" && p.extension() != L".EXE") throw Error("en Windows solo se pueden iniciar archivos .exe");
#endif
    if (!fs::is_regular_file(p)) throw Error("no existe " + rel + " dentro de la app");
    return p;
}

fs::path App::runnable(const std::string& rel) const {
    fs::path p = resolve_exe(rel);
#ifndef _WIN32
    // Si se instalo desde Windows no hay permiso de ejecucion que copiar.
    fs::permissions(p, fs::perms::owner_exec, fs::perm_options::add);
#endif
    return p;
}

void App::exec(Channel& ch, const std::string& exe, const std::vector<std::string>& args, const std::vector<std::string>& env) {
    Process::Spec spec;
    Socket io;
    {
        std::lock_guard<std::mutex> l(op_);
        spec.exe = runnable(exe);
    }
    spec.cwd = files_;
    spec.log_file = dir_ / "log.txt";
    spec.args = args;
    spec.env = env;
    spec.stdio = &io;
    auto p = Process::start(spec);
    ch.send(Msg::Ok);
    relay(ch, io, true);  // si la CLI se corta, la excepcion destruye p y mata el arbol
    for (int i = 0; i < 40 && p->running(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
    p->stop();
    ch.send(Msg::Exit, {std::to_string(p->exit_code())});
}

long App::start(const std::string& exe, const std::vector<std::string>& args, const std::vector<std::string>& env) {
    std::lock_guard<std::mutex> l(op_);
    Process::Spec spec;
    spec.exe = runnable(exe);
    spec.cwd = files_;
    spec.log_file = dir_ / "log.txt";
    spec.args = args;
    spec.env = env;
    stop();
    // Se toma antes de arrancar: append_debug_output espera a que proc_ exista y no pierde los primeros mensajes.
    std::lock_guard<std::mutex> l2(proc_m_);
    proc_ = Process::start(spec);
    return proc_->pid();
}

bool App::append_debug_output(unsigned long pid, const std::string& text) {
    auto p = process();
    if (!p || !p->owns(pid)) return false;
    std::ofstream f(dir_ / "log.txt", std::ios::binary | std::ios::app);
    f.write(text.data(), (std::streamsize)text.size());
    return true;
}

bool App::stop() {
    auto p = process();
    if (!p || !p->running()) return false;
    p->stop();
    return true;
}

void App::uninstall() {
    std::lock_guard<std::mutex> l(op_);
    stop();
    {
        std::lock_guard<std::mutex> l2(proc_m_);
        proc_.reset();
    }
    retry_locked(id, [&](std::error_code& ec) { fs::remove_all(dir_, ec); });
}

void App::logs(Channel& ch, bool follow) {
    std::ifstream f(dir_ / "log.txt", std::ios::binary);
    auto p = process();
    std::vector<char> buf(32 * 1024);
    std::streamoff offset = 0;
    for (;;) {
        // Se consulta antes de leer: si ya termino, lo que quede en el archivo es el final.
        bool alive = p && p->running();
#ifdef _WIN32
        if (p && !alive && follow) std::this_thread::sleep_for(std::chrono::milliseconds(150));  // ultimos OutputDebugString
#endif
        for (;;) {
            f.clear();
            f.seekg(offset);  // sin esto, libc++ no vuelve a leer despues del primer fin de archivo
            f.read(buf.data(), (std::streamsize)buf.size());
            if (f.gcount() <= 0) break;
            offset += f.gcount();
            ch.send_data(buf.data(), (size_t)f.gcount());
        }
        if (!follow || !alive) break;
        if (ch.readable(100)) return;  // la CLI no manda nada en este modo: se desconecto
    }
    if (p && !p->running()) ch.send(Msg::Exit, {std::to_string(p->exit_code())});
    else ch.send(Msg::End);
}

std::shared_ptr<App> Apps::get(const std::string& id, bool must_exist) {
    if (!is_valid_app_id(id)) throw Error("nombre de app invalido: usa letras, numeros, punto, guion o guion bajo");
    std::lock_guard<std::mutex> l(m_);
    auto& a = apps_[id];
    if (!a) a = std::make_shared<App>(id);
    if (must_exist && !a->installed()) throw Error("la app \"" + id + "\" no esta instalada");
    return a;
}

std::vector<std::shared_ptr<App>> Apps::installed() {
    std::vector<std::string> ids;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(apps_dir(), ec)) {
        std::string id = to_utf8(e.path().filename());
        if (is_valid_app_id(id)) ids.push_back(id);
    }
    std::sort(ids.begin(), ids.end());
    std::vector<std::shared_ptr<App>> out;
    for (auto& id : ids) {
        auto a = get(id, false);
        if (a->installed()) out.push_back(a);
    }
    return out;
}

void Apps::debug_output(unsigned long pid, const std::string& text) {
    std::vector<std::shared_ptr<App>> all;
    {
        std::lock_guard<std::mutex> l(m_);
        for (auto& [id, a] : apps_) all.push_back(a);
    }
    for (auto& a : all) if (a->append_debug_output(pid, text)) return;
}

void Apps::stop_all() {
    std::lock_guard<std::mutex> l(m_);
    for (auto& [id, a] : apps_) a->stop();
}
