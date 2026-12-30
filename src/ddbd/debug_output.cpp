#include "debug_output.h"

#ifndef _WIN32
bool watch_debug_output(std::function<void(unsigned long, const std::string&)>) { return true; }
#else
#include <winsock2.h>
#include <windows.h>

#include <thread>

#include "../common/util.h"

// Protocolo de Windows: 4096 bytes compartidos (PID + texto ANSI) y dos eventos de sincronizacion.
bool watch_debug_output(std::function<void(unsigned long, const std::string&)> on_text) {
    struct Buffer {
        DWORD pid;
        char text[4096 - sizeof(DWORD)];
    };
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, L"DBWIN_BUFFER_READY");
    if (!ready || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (ready) CloseHandle(ready);
        return false;
    }
    HANDLE data = CreateEventW(nullptr, FALSE, FALSE, L"DBWIN_DATA_READY");
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Buffer), L"DBWIN_BUFFER");
    auto* buf = map ? (const Buffer*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(Buffer)) : nullptr;
    if (!data || !buf) {
        if (data) CloseHandle(data);
        if (map) CloseHandle(map);
        CloseHandle(ready);
        return false;
    }
    std::thread([=] {
        for (;;) {
            SetEvent(ready);
            if (WaitForSingleObject(data, INFINITE) != WAIT_OBJECT_0) return;
            DWORD pid = buf->pid;
            std::string ansi(buf->text, strnlen(buf->text, sizeof buf->text));
            wchar_t wide[sizeof buf->text];
            int n = MultiByteToWideChar(CP_ACP, 0, ansi.data(), (int)ansi.size(), wide, (int)(sizeof wide / sizeof *wide));
            char utf8[sizeof wide / sizeof *wide * 3];
            int m = n > 0 ? WideCharToMultiByte(CP_UTF8, 0, wide, n, utf8, sizeof utf8, nullptr, nullptr) : 0;
            std::string text(utf8, (size_t)m);
            // Cada llamada es un mensaje, con o sin salto de linea. Uno que lleno el buffer sigue en la proxima.
            if (!text.empty() && text.back() != '\n' && ansi.size() < sizeof buf->text - 8) text += '\n';
            if (!text.empty()) on_text(pid, text);
        }
    }).detach();
    return true;
}
#endif
