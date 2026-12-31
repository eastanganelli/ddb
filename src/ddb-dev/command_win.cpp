#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <atomic>

#include "command.h"

static std::atomic<bool> g_interrupted{false};

// Un manejador, y no SetConsoleCtrlHandler(nullptr, TRUE), porque eso lo heredaria el programa hijo.
static BOOL WINAPI on_ctrl(DWORD type) {
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) return FALSE;
    g_interrupted = true;
    return TRUE;
}
void watch_interrupts() { SetConsoleCtrlHandler(on_ctrl, TRUE); }
int interrupted() { return g_interrupted ? 2 : 0; }

// Solo .exe: un .cmd o .bat pasaria por cmd.exe, que interpreta los argumentos de otra forma.
fs::path find_program(const std::string& name) {
    const wchar_t* path = _wgetenv(L"PATH");
    std::wstring all = path ? path : L"";
    for (size_t start = 0; start <= all.size();) {
        size_t end = std::min(all.find(L';', start), all.size());
        std::wstring dir = all.substr(start, end - start);
        start = end + 1;
        if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"') dir = dir.substr(1, dir.size() - 2);
        if (!fs::path(dir).is_absolute()) continue;
        fs::path p = fs::path(dir) / to_path(name + ".exe");
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return p;
    }
    return {};
}

// Con out == nullptr, el programa usa la consola o las redirecciones de ddb-dev.
static HANDLE spawn(const fs::path& exe, const std::vector<std::string>& args, HANDLE in, HANDLE out, HANDLE err, HANDLE group = nullptr) {
    STARTUPINFOW si{};
    si.cb = sizeof si;
    if (out) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in;
        si.hStdOutput = out;
        si.hStdError = err;
    }
    std::wstring cmd = command_line(exe, args);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, group ? CREATE_SUSPENDED : 0, nullptr, nullptr, &si, &pi)) {
        DWORD e = GetLastError();
        throw Error("no se pudo ejecutar " + to_utf8(exe) + ": " + win_error(e));
    }
    if (group) {
        AssignProcessToJobObject(group, pi.hProcess);
        ResumeThread(pi.hThread);
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static int wait_for(HANDLE p) {
    DWORD code = 1;
    WaitForSingleObject(p, INFINITE);
    GetExitCodeProcess(p, &code);
    CloseHandle(p);
    return (int)code;
}

int run(const fs::path& exe, const std::vector<std::string>& args, Output out) {
    if (out == Output::Inherit) return wait_for(spawn(exe, args, nullptr, nullptr, nullptr));
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    return wait_for(spawn(exe, args, GetStdHandle(STD_INPUT_HANDLE), err, err));
}

// process_ es un Job de Windows: docker.exe lanza a docker-compose.exe, y hay que cortar a los dos.
void Job::stop() {
    std::lock_guard<std::mutex> l(m_);
    stopped_ = true;
    if (process_) TerminateJobObject((HANDLE)process_, 1);
}

int capture(const fs::path& exe, const std::vector<std::string>& args, std::string& out, Job* job) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE r, w;
    if (!CreatePipe(&r, &w, &sa, 0)) throw Error("no se pudo crear un pipe");
    SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE group = job ? CreateJobObjectW(nullptr, nullptr) : nullptr;
    HANDLE p = spawn(exe, args, nul, w, w, group);
    if (job && !job->attach((intptr_t)group)) TerminateJobObject(group, 1);
    CloseHandle(w);
    CloseHandle(nul);
    out.clear();
    char b[4096];
    DWORD n = 0;
    while (ReadFile(r, b, sizeof b, &n, nullptr) && n) append_tail(out, b, n);
    CloseHandle(r);
    int code = wait_for(p);
    if (job) {
        job->detach();
        CloseHandle(group);
    }
    return code;
}
#endif
