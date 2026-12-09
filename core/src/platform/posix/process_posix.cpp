// EUM Emulator - process runner for POSIX hosts (CI, dev boxes, tests).
// The shipped product is Windows-only; this exists so the adb/APK logic is
// testable against a fake `adb` script without a Windows machine.
// SPDX-License-Identifier: Apache-2.0
#ifndef _WIN32

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vector>

#include "eum/process.hpp"

namespace eum {
namespace {

std::string trim_ws(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    std::size_t start = 0;
    while (start < s.size() && (s[start] == '\n' || s[start] == '\r' || s[start] == ' ')) ++start;
    return s.substr(start);
}

}  // namespace

bool path_exists(const std::string& path) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) return false;
    return S_ISREG(st.st_mode) || S_ISDIR(st.st_mode);
}

std::string exe_dir() {
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    std::string full(buf, static_cast<std::size_t>(n));
    const auto slash = full.find_last_of('/');
    return slash == std::string::npos ? std::string{} : full.substr(0, slash);
}

ProcessResult run_capture(const std::string& exe, const std::vector<std::string>& args,
                          int timeout_ms) {
    ProcessResult r;

    std::vector<std::string> argv_storage;
    argv_storage.push_back(exe);
    for (const auto& a : args) argv_storage.push_back(a);
    std::vector<char*> argv;
    argv.reserve(argv_storage.size() + 1);
    for (auto& s : argv_storage) argv.push_back(const_cast<char*>(s.c_str()));
    argv.push_back(nullptr);

    int pipefd[2];
    if (::pipe(pipefd) != 0) {
        r.error = std::string("pipe: ") + std::strerror(errno);
        return r;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        r.error = std::string("fork: ") + std::strerror(errno);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return r;
    }

    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::dup2(pipefd[1], STDERR_FILENO);
        ::close(pipefd[1]);
        ::execv(argv[0], argv.data());
        // exec failed: write a marker so the parent does not look at a blank run
        const char msg[] = "exec-failed";
        (void)!::write(STDOUT_FILENO, msg, sizeof(msg) - 1);
        ::_exit(127);
    }

    r.started = true;
    ::close(pipefd[1]);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    bool timed_out = false;
    char buf[4096];
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timed_out = true;
            break;
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        struct pollfd pfd {};
        pfd.fd = pipefd[0];
        pfd.events = POLLIN;
        const int rc = ::poll(&pfd, 1, static_cast<int>(left > 500 ? 500 : left));
        if (rc < 0 && errno != EINTR) break;
        if (rc == 0) continue;
        const ssize_t got = ::read(pipefd[0], buf, sizeof(buf));
        if (got > 0) {
            r.output.append(buf, static_cast<std::size_t>(got));
            continue;
        }
        if (got == 0) break;  // EOF: child closed stdout
        if (errno == EINTR) continue;
        break;
    }
    if (timed_out) ::kill(pid, SIGKILL);

    ::close(pipefd[0]);

    int status = 0;
    if (::waitpid(pid, &status, 0) == pid) {
        if (WIFEXITED(status)) {
            r.exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            r.exit_code = -1;
            r.error = "killed by signal " + std::to_string(WTERMSIG(status));
        }
    }
    if (timed_out) {
        r.exit_code = -1;
        r.error = "timeout after " + std::to_string(timeout_ms) + " ms";
    }
    r.output = trim_ws(r.output);
    return r;
}

}  // namespace eum

#endif  // !_WIN32
