#include "autostart.h"

#include "../common/util.h"
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#endif

// En los tres sistemas el agente arranca dentro de la sesion grafica del usuario, no como
// servicio: un servicio de Windows corre en la sesion 0 y las ventanas de la app no se verian.

#ifdef _WIN32
static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

std::string set_autostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) throw Error("no se pudo abrir el registro");
    LSTATUS rc;
    if (on) {
        std::wstring v = L"\"" + executable_path().wstring() + L"\"";
        rc = RegSetValueExW(k, L"ddbd", 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(k, L"ddbd");
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    if (rc != ERROR_SUCCESS) throw Error("no se pudo modificar el registro");
    return "HKCU\\...\\CurrentVersion\\Run";
}
#else
static std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    for (size_t i = 0; (i = s.find(from, i)) != std::string::npos; i += to.size()) s.replace(i, from.size(), to);
    return s;
}

std::string set_autostart(bool on) {
    const char* home = std::getenv("HOME");
    if (!home) throw Error("no se encontro $HOME");
    std::string exe = to_utf8(executable_path());
#ifdef __APPLE__
    fs::path file = fs::path(home) / "Library/LaunchAgents/dev.ddb.agent.plist";
    exe = replace_all(replace_all(replace_all(exe, "&", "&amp;"), "<", "&lt;"), ">", "&gt;");
    std::string body =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\"><dict>\n"
        "  <key>Label</key><string>dev.ddb.agent</string>\n"
        "  <key>ProgramArguments</key><array><string>" + exe + "</string></array>\n"
        "  <key>RunAtLoad</key><true/>\n"
        "  <key>LimitLoadToSessionType</key><string>Aqua</string>\n"
        "</dict></plist>\n";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    fs::path file = (xdg && *xdg ? fs::path(xdg) : fs::path(home) / ".config") / "autostart/ddbd.desktop";
    exe = replace_all(replace_all(exe, "\\", "\\\\\\\\"), "\"", "\\\\\"");
    exe = replace_all(replace_all(replace_all(exe, "$", "\\\\$"), "`", "\\\\`"), "%", "%%");
    std::string body = "[Desktop Entry]\nType=Application\nName=ddbd\nComment=Desktop Debug Bridge\nExec=\"" + exe + "\"\nTerminal=false\n";
#endif
    if (on) {
        fs::create_directories(file.parent_path());
        write_file(file, body);
    } else {
        fs::remove(file);
    }
    return to_utf8(file);
}
#endif
