#pragma once
#include <mutex>

#include "../common/util.h"

// Ejecuta un programa con sus argumentos separados: nunca pasa por una shell.
enum class Output { Inherit, ToStderr };

void watch_interrupts();   // Ctrl+C no mata a ddb-dev: corta el programa hijo, y ddb-dev puede limpiar
int interrupted();         // que senal lo corto (2 es Ctrl+C), o 0

fs::path find_program(const std::string& name);  // en el PATH, sin mirar la carpeta actual; vacia si no esta
int run(const fs::path& exe, const std::vector<std::string>& args, Output out = Output::Inherit);

// Permite cortar desde otro hilo lo que corre capture.
class Job {
public:
    void stop();
    bool stopped();
    bool attach(intptr_t process);  // los usa capture; attach falla si ya se pidio cortar
    void detach();
private:
    std::mutex m_;
    intptr_t process_ = 0;
    bool stopped_ = false;
};
// Junta stdout y stderr. De una salida enorme conserva el final.
int capture(const fs::path& exe, const std::vector<std::string>& args, std::string& out, Job* job = nullptr);
inline void append_tail(std::string& out, const char* data, size_t n) {
    out.append(data, n);
    if (out.size() > (2u << 20)) out.erase(0, out.size() - (1u << 20));
}
