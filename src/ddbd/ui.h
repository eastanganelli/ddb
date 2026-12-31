#pragma once
#include <atomic>
#include <string>
#include <vector>

#include "../common/trust.h"
#include "apps.h"
#include "pairing.h"

struct UiContext {
    Apps& apps;
    TrustStore& peers;
    PairOptions pair;
    std::atomic<bool>& stop;           // lo pone en true una senal: la interfaz se cierra
    std::vector<std::string> notices;  // lo que paso antes de abrirla
};

// Ocupa la terminal hasta que el usuario sale. No sabe nada de la red: solo mira y maneja Apps y TrustStore.
void run_ui(UiContext ctx);
