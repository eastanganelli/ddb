#pragma once
#include <functional>
#include <string>

// Windows: recibe lo que las apps escriben con OutputDebugString (Debug.WriteLine en .NET, TRACE en C++),
// que no pasa por stdout. Corre en un hilo propio hasta el final del proceso. En otros sistemas no hace nada.
// Devuelve false si otro programa (DebugView, por ejemplo) ya esta capturando.
bool watch_debug_output(std::function<void(unsigned long pid, const std::string& text)> on_text);
