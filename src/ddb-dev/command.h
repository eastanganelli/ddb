#pragma once
#include "../common/util.h"

// Ejecuta un programa con sus argumentos separados: nunca pasa por una shell.
enum class Output { Inherit, ToStderr };

void watch_interrupts();   // Ctrl+C no mata a ddb-dev: corta el programa hijo, y ddb-dev puede limpiar
int interrupted();         // que senal lo corto (2 es Ctrl+C), o 0

fs::path find_program(const std::string& name);  // en el PATH, sin mirar la carpeta actual; vacia si no esta
int run(const fs::path& exe, const std::vector<std::string>& args, Output out = Output::Inherit);
int capture(const fs::path& exe, const std::vector<std::string>& args, std::string& out);  // stdout y stderr juntos
