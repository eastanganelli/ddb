#pragma once
#include <thread>

#include "channel.h"

// Une un canal con un socket local en ambos sentidos, con control de flujo por creditos.
// El lado del agente termina cuando se cierra el socket local; el de la CLI, cuando el agente avisa.
void relay(Channel& ch, Socket& local, bool agent_side);

// Une stdin/stdout de este proceso con un socket (hilos propios; no vuelve a usarse stdin despues).
// Para no perder salida: cerrar la escritura del socket y esperar a "writer".
Socket stdio_socket(std::thread& writer);
