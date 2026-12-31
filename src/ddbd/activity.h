#pragma once
#include <functional>
#include <string>

// Lo que el agente va contando. Por defecto sale por stdout; la interfaz lo desvia a su propia lista.
void report(const std::string& line);
void report_to(std::function<void(const std::string&)> sink);  // vacio: vuelve a stdout
