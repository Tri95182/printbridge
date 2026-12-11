/*
 * SPDX-License-Identifier: MIT
 */

#include "process.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace pb {
namespace {

int make_cloexec_pipe(int fds[2]) {
    if (pipe(fds) != 0) {
        return -1;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return 0;
}

void close_fds_from(int first) {
    const long max_fd = sysconf(_SC_OPEN_MAX);
    for (long fd = first; fd < (max_fd > 0 ? max_fd : 1024); ++fd) {
        close(static_cast<int>(fd));
    }
}

} // namespace

bool program_exists(const std::string& name) {
    if (name.find('/') != std::string::npos) {
        return access(name.c_str(), X_OK) == 0;
    }
    const char* path_env = std::getenv("PATH");
    std::string path = path_env ? path_env : "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin";
    size_t start = 0;
    while (start <= path.size()) {
        const auto end = path.find(':', start);
        const auto dir = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!dir.empty()) {
            const auto candidate = dir + "/" + name;
            struct stat st {};
            if (stat(candidate.c_str(), &st) == 0 && S_ISREG(st.st_mode) &&
                access(candidate.c_str(), X_OK) == 0) {
                return true;
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return false;
}

ProcessResult run_process(const std::vector<std::string>& argv,
                          const std::string& stdin_data,
                          int timeout_ms,
                          size_t max_output) {
    ProcessResult result;
    if (argv.empty()) {
        result.output = "no command";
        return result;
    }
    if (timeout_ms <= 0) {
        timeout_ms = 30000;
    }

    int out_pipe[2];
    int in_pipe[2];
    if (make_cloexec_pipe(out_pipe) != 0) {
        result.output = std::string("pipe failed: ") + std::strerror(errno);
        return result;
    }
    if (make_cloexec_pipe(in_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        result.output = std::string("pipe failed: ") + std::strerror(errno);
        return result;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(in_pipe[0]);
        close(in_pipe[1]);
        result.output = std::string("fork failed: ") + std::strerror(errno);
        return result;
    }

    if (pid == 0) {
        // Child. Own process group so a timeout can kill helpers it spawns.
        setpgid(0, 0);
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(out_pipe[1], STDERR_FILENO);
        close_fds_from(3);
        setenv("LC_ALL", "C", 1);
        setenv("LANG", "C", 1);
        std::vector<char*> args;
        args.reserve(argv.size() + 1);
        for (const auto& arg : argv) {
            args.push_back(const_cast<char*>(arg.c_str()));
        }
        args.push_back(nullptr);
        execvp(args[0], args.data());
        const char* message = "exec failed\n";
        (void)!write(STDERR_FILENO, message, std::strlen(message));
        _exit(127);
    }

    close(out_pipe[1]);
    close(in_pipe[0]);

    // Feed stdin without blocking on a child that never reads it.
    int in_fd = in_pipe[1];
    fcntl(in_fd, F_SETFL, O_NONBLOCK);
    size_t written = 0;
    if (stdin_data.empty()) {
        close(in_fd);
        in_fd = -1;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char buffer[4096];
    bool out_open = true;
    signal(SIGPIPE, SIG_IGN);

    while (out_open) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            result.timed_out = true;
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            break;
        }
        const int wait_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());

        pollfd fds[2];
        nfds_t count = 0;
        fds[count++] = {out_pipe[0], POLLIN, 0};
        if (in_fd >= 0) {
            fds[count++] = {in_fd, POLLOUT, 0};
        }
        const int ready = poll(fds, count, wait_ms > 250 ? 250 : wait_ms);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            const ssize_t n = read(out_pipe[0], buffer, sizeof(buffer));
            if (n > 0) {
                if (result.output.size() < max_output) {
                    result.output.append(buffer, static_cast<size_t>(n));
                }
            }
            else if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN)) {
                out_open = false;
            }
        }
        if (in_fd >= 0 && count > 1 && (fds[1].revents & (POLLOUT | POLLERR | POLLHUP))) {
            if (fds[1].revents & (POLLERR | POLLHUP)) {
                close(in_fd);
                in_fd = -1;
            }
            else {
                const ssize_t n = write(in_fd, stdin_data.data() + written, stdin_data.size() - written);
                if (n > 0) {
                    written += static_cast<size_t>(n);
                }
                if (n < 0 && errno != EAGAIN && errno != EINTR) {
                    close(in_fd);
                    in_fd = -1;
                }
                else if (written >= stdin_data.size()) {
                    close(in_fd);
                    in_fd = -1;
                }
            }
        }
    }

    if (in_fd >= 0) {
        close(in_fd);
    }
    close(out_pipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!result.timed_out && WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    }
    return result;
}

} // namespace pb
