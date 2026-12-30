#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <map>
#include <thread>

#include "../common/util.h"
#include "process.h"

namespace {
class WinProcess : public Process {
public:
    WinProcess(HANDLE p, HANDLE job, DWORD pid) : p_(p), job_(job), pid_(pid) {}
    ~WinProcess() override {
        stop();
        CloseHandle(p_);
        CloseHandle(job_);
    }
    bool running() override { return WaitForSingleObject(p_, 0) == WAIT_TIMEOUT; }
    int exit_code() override {
        DWORD c = 0;
        GetExitCodeProcess(p_, &c);
        return (int)c;
    }
    long pid() override { return (long)pid_; }
    bool owns(unsigned long pid) override {
        if (pid == pid_) return true;  // vale aunque ya haya terminado: el handle abierto reserva el PID
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        BOOL in = FALSE;
        if (h) {
            IsProcessInJob(h, job_, &in);
            CloseHandle(h);
        }
        return in;
    }
    void stop() override {
        TerminateJobObject(job_, 1);
        WaitForSingleObject(p_, 5000);
    }

private:
    HANDLE p_, job_;
    DWORD pid_;
};

std::string win_error(DWORD e) {
    wchar_t* w = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, e, 0, (LPWSTR)&w, 0, nullptr);
    std::string s = n ? to_utf8(fs::path(std::wstring(w, n))) : "";
    LocalFree(w);
    return printable(s, 300) + " [" + std::to_string(e) + "]";
}

// Reglas de comillas de CommandLineToArgvW.
void append_arg(std::wstring& cmd, const std::wstring& a) {
    if (!cmd.empty()) cmd += L' ';
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        cmd += a;
        return;
    }
    cmd += L'"';
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        cmd.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        cmd += c;
    }
    cmd.append(slashes * 2, L'\\');
    cmd += L'"';
}

// Bloque de entorno UTF-16 ordenado, con las claves sin distinguir mayusculas.
std::wstring environment(const std::vector<std::string>& extra) {
    auto less = [](const std::wstring& a, const std::wstring& b) { return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN; };
    std::map<std::wstring, std::wstring, decltype(less)> vars(less);
    auto add = [&](const std::wstring& kv) {
        size_t eq = kv.find(L'=', 1);  // "=C:=..." es una entrada valida de Windows
        if (eq != std::wstring::npos) vars[kv.substr(0, eq)] = kv.substr(eq + 1);
    };
    wchar_t* env = GetEnvironmentStringsW();
    for (wchar_t* p = env; *p; p += wcslen(p) + 1) add(p);
    FreeEnvironmentStringsW(env);
    for (auto& e : extra) add(to_path(e).wstring());
    std::wstring out;
    for (auto& [k, v] : vars) out += k + L'=' + v + L'\0';
    return out + L'\0';
}

// Los pipes de Windows no se pueden esperar junto con sockets: dos hilos los pasan a un socket interno.
Socket bridge_pipes(HANDLE child_in, HANDLE child_out) {
    auto p = Socket::pair();
    auto inner = std::make_shared<Socket>(std::move(p.second));
    std::thread([inner, child_out] {
        char b[16 * 1024];
        DWORD n = 0;
        while (ReadFile(child_out, b, sizeof b, &n, nullptr) && n)
            for (DWORD off = 0; off < n;) {
                int w = inner->send(b + off, n - off);
                if (w <= 0) { off = n; break; }
                off += (DWORD)w;
            }
        inner->shutdown_write();
        CloseHandle(child_out);
    }).detach();
    std::thread([inner, child_in] {
        char b[16 * 1024];
        int n;
        bool ok = true;
        while (ok && (n = inner->recv(b, sizeof b)) > 0)
            for (DWORD off = 0, w = 0; ok && off < (DWORD)n; off += w) ok = WriteFile(child_in, b + off, (DWORD)n - off, &w, nullptr);
        CloseHandle(child_in);
    }).detach();
    return std::move(p.first);
}
}  // namespace

std::unique_ptr<Process> Process::start(const Spec& spec) {
    const fs::path &exe = spec.exe, &cwd = spec.cwd, &log_file = spec.log_file;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    if (!spec.stdio) CloseHandle(CreateFileW(log_file.c_str(), GENERIC_WRITE, share, nullptr, CREATE_ALWAYS, 0, nullptr));
    HANDLE log = CreateFileW(log_file.c_str(), FILE_APPEND_DATA | SYNCHRONIZE, share, &sa, OPEN_ALWAYS, 0, nullptr);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, share, &sa, OPEN_EXISTING, 0, nullptr);
    if (log == INVALID_HANDLE_VALUE || nul == INVALID_HANDLE_VALUE) throw Error("no se pudo preparar el log");

    HANDLE in = nul, out = log, our_in = nullptr, our_out = nullptr;
    if (spec.stdio) {
        if (!CreatePipe(&in, &our_in, &sa, 0) || !CreatePipe(&our_out, &out, &sa, 0)) throw Error("no se pudieron crear los pipes");
    }

    // Se heredan solo estos handles, nunca los sockets del agente.
    SIZE_T sz = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &sz);
    std::vector<char> attr(sz);
    auto* al = (LPPROC_THREAD_ATTRIBUTE_LIST)attr.data();
    InitializeProcThreadAttributeList(al, 1, 0, &sz);
    HANDLE inherit[3] = {log, in, out};
    UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, (spec.stdio ? 3 : 2) * sizeof(HANDLE), nullptr, nullptr);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = out;
    si.StartupInfo.hStdError = log;
    si.lpAttributeList = al;

    std::wstring cmd;
    append_arg(cmd, exe.wstring());
    for (auto& a : spec.args) append_arg(cmd, to_path(a).wstring());

    // Job con KILL_ON_JOB_CLOSE: si el agente muere, no quedan apps huerfanas.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);

    std::wstring env = environment(spec.env);
    PROCESS_INFORMATION pi{};
    // CREATE_NO_WINDOW solo oculta la consola; las ventanas de una app grafica se ven igual.
    BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                             env.data(), cwd.c_str(),
                             &si.StartupInfo, &pi);
    DWORD err = GetLastError();
    DeleteProcThreadAttributeList(al);
    CloseHandle(log);
    CloseHandle(nul);
    if (spec.stdio) {
        CloseHandle(in);
        CloseHandle(out);
        if (!ok) {
            CloseHandle(our_in);
            CloseHandle(our_out);
        }
    }
    if (!ok) {
        CloseHandle(job);
        throw Error("no se pudo ejecutar " + to_utf8(exe.filename()) + ": " + win_error(err));
    }
    if (!AssignProcessToJobObject(job, pi.hProcess)) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(job);
        throw Error("no se pudo asignar el proceso a un job");
    }
    if (spec.stdio) *spec.stdio = bridge_pipes(our_in, our_out);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return std::make_unique<WinProcess>(pi.hProcess, job, pi.dwProcessId);
}
#endif
