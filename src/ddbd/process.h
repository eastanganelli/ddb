#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "../common/net.h"

// App lanzada por el agente, junto con todos sus procesos hijos.
class Process {
public:
    struct Spec {
        std::filesystem::path exe, cwd, log_file;
        std::vector<std::string> args, env;  // env: "CLAVE=valor", se suma al entorno del agente
        Socket* stdio = nullptr;             // si no es nulo, recibe stdin/stdout del proceso
    };
    // stdout y stderr van a log_file (se trunca). Con stdio, solo stderr y se agrega al final.
    static std::unique_ptr<Process> start(const Spec& spec);
    virtual ~Process() = default;
    virtual bool running() = 0;
    virtual int exit_code() = 0;  // valido cuando !running(); en POSIX, 128+N si murio por la senal N
    virtual long pid() = 0;
    virtual bool owns(unsigned long pid) = 0;  // el proceso principal o alguno de sus hijos (solo Windows)
    virtual void stop() = 0;      // bloquea hasta que termina todo el arbol
};
