#ifndef _WIN32
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>

#include "command.h"

extern char** environ;

static volatile sig_atomic_t g_signal = 0;
static volatile pid_t g_child = 0;

static void on_signal(int sig, siginfo_t* info, void*) {
    g_signal = sig;
    // El Ctrl+C de la terminal ya le llega al hijo (viene del nucleo, sin PID). Un kill, no.
    if (g_child > 0 && info && info->si_pid != 0) kill(g_child, sig);
}

// Un manejador, y no SIG_IGN, porque SIG_IGN lo heredaria el programa hijo.
void watch_interrupts() {
    for (int sig : {SIGINT, SIGTERM, SIGHUP}) {
        struct sigaction old{}, sa{};
        sigaction(sig, nullptr, &old);
        if (old.sa_handler == SIG_IGN) continue;  // nohup, o en segundo plano
        sa.sa_sigaction = on_signal;
        sa.sa_flags = SA_SIGINFO;
        sigaction(sig, &sa, nullptr);
    }
}
int interrupted() { return g_signal; }

fs::path find_program(const std::string& name) {
    const char* path = std::getenv("PATH");
    for (auto& dir : split(path ? path : "", ':')) {
        if (dir.empty() || dir[0] != '/') continue;
        fs::path p = to_path(dir) / name;
        std::error_code ec;
        if (fs::is_regular_file(p, ec) && access(p.c_str(), X_OK) == 0) return p;
    }
    return {};
}

static pid_t spawn(const fs::path& exe, const std::vector<std::string>& args, posix_spawn_file_actions_t* fa) {
    std::vector<char*> argv{const_cast<char*>(exe.c_str())};
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    int e = posix_spawn(&pid, exe.c_str(), fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(fa);
    if (e) throw Error("no se pudo ejecutar " + to_utf8(exe) + ": " + strerror(e));
    g_child = pid;
    return pid;
}

static int wait_for(pid_t pid) {
    int st = 0;
    while (waitpid(pid, &st, 0) < 0)
        if (errno != EINTR) throw Error("no se pudo esperar a docker");
    g_child = 0;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

int run(const fs::path& exe, const std::vector<std::string>& args, Output out) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (out == Output::ToStderr) posix_spawn_file_actions_adddup2(&fa, 2, 1);
    return wait_for(spawn(exe, args, &fa));
}

void Job::stop() {
    std::lock_guard<std::mutex> l(m_);
    stopped_ = true;
    if (process_) kill((pid_t)process_, SIGTERM);
}

int capture(const fs::path& exe, const std::vector<std::string>& args, std::string& out, Job* job) {
    int p[2];
    if (pipe(p) != 0) throw Error("no se pudo crear un pipe");
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, p[1], 1);
    posix_spawn_file_actions_adddup2(&fa, p[1], 2);
    pid_t pid = spawn(exe, args, &fa);
    if (job && !job->attach(pid)) kill(pid, SIGTERM);
    close(p[1]);
    out.clear();
    char b[4096];
    for (;;) {
        ssize_t n = read(p[0], b, sizeof b);
        if (n > 0) append_tail(out, b, (size_t)n);
        else if (n == 0 || errno != EINTR) break;
    }
    close(p[0]);
    if (job) job->detach();  // antes de esperarlo: despues, el PID puede ser de otro
    return wait_for(pid);
}
#endif
