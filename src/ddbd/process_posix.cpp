#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <mutex>
#include <thread>

#include "../common/util.h"
#include "process.h"

namespace {
class PosixProcess : public Process {
public:
    explicit PosixProcess(pid_t p) : pid_(p) {}
    ~PosixProcess() override { stop(); }

    bool running() override {
        std::lock_guard<std::mutex> l(m_);
        return !reap();
    }
    int exit_code() override {
        std::lock_guard<std::mutex> l(m_);
        return code_;
    }
    long pid() override { return pid_; }
    bool owns(unsigned long pid) override { return (pid_t)pid == pid_; }

    void stop() override {
        std::lock_guard<std::mutex> l(m_);
        if (reap()) return;
        kill(-pid_, SIGTERM);
        for (int i = 0; i < 60 && !reap(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        kill(-pid_, SIGKILL);  // tambien alcanza a hijos que ignoraron SIGTERM
        while (!reap()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

private:
    bool reap() {
        if (done_) return true;
        int st = 0;
        pid_t r = waitpid(pid_, &st, WNOHANG);
        if (r == 0 || (r < 0 && errno == EINTR)) return false;
        done_ = true;
        if (r > 0) code_ = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        return true;
    }
    pid_t pid_;
    std::mutex m_;
    bool done_ = false;
    int code_ = -1;
};
}  // namespace

extern char** environ;

std::unique_ptr<Process> Process::start(const Spec& spec) {
    std::vector<char*> argv, envp;
    std::string exe_s = spec.exe.string(), cwd_s = spec.cwd.string();
    argv.push_back(exe_s.data());
    for (auto& e : spec.env) envp.push_back(const_cast<char*>(e.c_str()));
    for (char** e = environ; *e; ++e) {
        size_t key = std::string(*e).find('=') + 1;
        bool replaced = false;
        for (auto& n : spec.env) replaced |= n.compare(0, key, *e, key) == 0;
        if (!replaced) envp.push_back(*e);
    }
    envp.push_back(nullptr);
    for (auto& a : spec.args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    int log = open(spec.log_file.c_str(), O_CREAT | (spec.stdio ? 0 : O_TRUNC) | O_WRONLY | O_APPEND | O_CLOEXEC, 0600);
    int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
    std::pair<Socket, Socket> io;
    if (spec.stdio) io = Socket::pair();
    const int in_fd = spec.stdio ? io.second.raw() : null, out_fd = spec.stdio ? io.second.raw() : log;
    int err[2];  // el hijo avisa por aca si exec falla; si exec funciona, se cierra solo
    if (log < 0 || null < 0 || pipe(err) != 0) throw Error("no se pudo preparar el log");
    fcntl(err[0], F_SETFD, FD_CLOEXEC);
    fcntl(err[1], F_SETFD, FD_CLOEXEC);
    int max_fd = (int)sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 4096) max_fd = 4096;

    pid_t pid = fork();
    if (pid == 0) {  // solo funciones async-signal-safe hasta exec
        setpgid(0, 0);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        dup2(in_fd, 0);
        dup2(out_fd, 1);
        dup2(log, 2);
        for (int fd = 3; fd < max_fd; ++fd)
            if (fd != err[1]) close(fd);
        if (chdir(cwd_s.c_str()) == 0) execve(exe_s.c_str(), argv.data(), envp.data());
        int e = errno;
        ssize_t ignored = write(err[1], &e, sizeof e);
        (void)ignored;
        _exit(127);
    }
    close(log);
    close(null);
    close(err[1]);
    if (pid < 0) {
        close(err[0]);
        throw Error("fork fallo");
    }
    setpgid(pid, pid);  // repetido en el padre para no depender de quien corre primero
    int e = 0;
    ssize_t n;
    do n = read(err[0], &e, sizeof e);
    while (n < 0 && errno == EINTR);
    close(err[0]);
    if (n > 0) {
        waitpid(pid, nullptr, 0);
        std::string hint = e == ENOEXEC ? " (¿binario de otro sistema o arquitectura?)" : "";
        throw Error("no se pudo ejecutar " + spec.exe.filename().string() + ": " + strerror(e) + hint);
    }
    if (spec.stdio) *spec.stdio = std::move(io.first);
    return std::make_unique<PosixProcess>(pid);
}
#endif
