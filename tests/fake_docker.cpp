// docker simulado para tests/launcher.py: anota cada llamada en FAKE_LOG y responde lo que pidan las variables FAKE_*.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

#include "../src/common/util.h"

static std::string var(const char* name, const char* otherwise) {
    const char* v = std::getenv(name);
    return v ? v : otherwise;
}

int main(int argc, char** argv) {
    auto v = utf8_args(argc, argv);
    std::string line, all;
    for (auto& a : v) {
        line += "[" + a + "]";
        all += a + " ";
    }
    std::ofstream(to_path(var("FAKE_LOG", "docker.log")), std::ios::app | std::ios::binary) << line << "\n";

    auto starts = [&](const char* s) { return all.rfind(s, 0) == 0; };
    auto code = [](const char* name) { return std::atoi(var(name, "0").c_str()); };
    if (starts("compose version")) {
        printf("WARNING: advertencia previa\n%s\n", var("FAKE_COMPOSE", "2.17.0").c_str());
        return code("FAKE_COMPOSE_RC");
    }
    if (starts("version ")) {
        printf("Cannot connect to the Docker daemon\n");
        return code("FAKE_DAEMON_RC");
    }
    if (starts("image inspect ")) return code("FAKE_INSPECT_RC");
    if (starts("pull ")) {
        printf("progreso de pull\n");
        return code("FAKE_PULL_RC");
    }
    if (starts("compose -f compose.yaml build ")) {
        printf("progreso de build\n");
        return code("FAKE_BUILD_RC");
    }
    if (starts("compose -f compose.yaml config ")) printf("WARNING: advertencia previa\nmi-app-dev\n");
    if (starts("compose -f compose.yaml run ") || starts("run ")) {
        printf("%s\n", var("FAKE_OUTPUT", "salida de la app").c_str());
        fflush(stdout);
        std::this_thread::sleep_for(std::chrono::seconds(code("FAKE_SLEEP")));
        return code("FAKE_RUN_RC");
    }
    return 0;
}
