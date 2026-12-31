#pragma once
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "../common/channel.h"
#include "../common/util.h"
#include "process.h"

// Una app instalada. En disco: apps/<id>/{files/, manifest, exe, log.txt}
class App {
public:
    explicit App(std::string id);
    const std::string id;

    // Recibe el manifiesto, pide solo lo que cambio y aplica todo junto al final.
    // prune=true (install) borra lo que se instalo antes y ya no esta; nunca toca lo que creo la app.
    void sync(Channel& ch, const std::string& subdir, bool prune);
    void set_exe(const std::string& rel);
    long start(const std::string& exe, const std::vector<std::string>& args, const std::vector<std::string>& env);
    // Ejecuta algo de la app con stdin/stdout conectados al canal (por ejemplo, un debugger).
    void exec(Channel& ch, const std::string& exe, const std::vector<std::string>& args, const std::vector<std::string>& env);
    bool stop();
    void uninstall();
    bool append_debug_output(unsigned long pid, const std::string& text);  // false si el PID no es de esta app
    void logs(Channel& ch, bool follow);
    bool installed() const;
    std::string status();
    bool running();
    std::string log_tail(size_t max) const;  // lineas completas del final del log
    std::string files_dir() const { return to_utf8(files_); }

private:
    std::set<std::string> manifest() const;
    void save_manifest(const std::set<std::string>& files) const;
    fs::path resolve_exe(std::string rel) const;
    fs::path runnable(const std::string& rel) const;
    std::shared_ptr<Process> process();

    fs::path dir_, files_;
    std::mutex op_;    // una operacion que modifica la app a la vez
    std::mutex proc_m_;
    std::shared_ptr<Process> proc_;
};

class Apps {
public:
    std::shared_ptr<App> get(const std::string& id, bool must_exist);
    std::vector<std::shared_ptr<App>> installed();
    void stop_all();
    void debug_output(unsigned long pid, const std::string& text);

private:
    std::mutex m_;
    std::map<std::string, std::shared_ptr<App>> apps_;
};
