#pragma once
#include <functional>

#include "command.h"

using Args = std::vector<std::string>;

struct Interrupted {};
void check_interrupt();  // entre un comando y otro, un Ctrl+C tiene que cortar todo

std::string app_id(const fs::path& dir);
std::string trim(const std::string& s);
std::string container_name();
std::string bind_mount(const fs::path& dir, const std::string& target);  // valor de --mount

fs::path find_docker();
void require_daemon(const fs::path& docker);
void require_compose(const fs::path& docker);
// Construye la imagen del proyecto de la carpeta actual si cambio compose.yaml. execute corre docker con esos argumentos.
void build_if_changed(const std::function<int(const Args&)>& execute);
