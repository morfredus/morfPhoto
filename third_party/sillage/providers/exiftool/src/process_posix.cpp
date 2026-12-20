// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-sillage-Commercial
#include <cerrno>
#include <csignal>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "process.h"

extern char** environ;

namespace sillage::detail {

struct ChildProcess::Impl {
    pid_t pid = -1;
    int in = -1;   // our end of the child's input
    int out = -1;  // our end of the child's output
    bool reaped = false;
    int status = 0;
};

ChildProcess::ChildProcess() : impl_(new Impl) {}
ChildProcess::~ChildProcess() {
    kill();
    if (impl_->in >= 0) ::close(impl_->in);
    if (impl_->out >= 0) ::close(impl_->out);
}

bool ChildProcess::start(const std::vector<std::string>& argv, bool pipeInput) {
    if (argv.empty() || impl_->pid >= 0) return false;
    int toChild[2] = {-1, -1}, fromChild[2] = {-1, -1};
    if (pipeInput && ::pipe(toChild) != 0) return false;
    if (::pipe(fromChild) != 0) {
        if (toChild[0] >= 0) { ::close(toChild[0]); ::close(toChild[1]); }
        return false;
    }
    // Our ends must not leak into other children of the host application.
    for (const int fd : {toChild[1], fromChild[0]})
        if (fd >= 0) ::fcntl(fd, F_SETFD, FD_CLOEXEC);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (pipeInput) posix_spawn_file_actions_adddup2(&fa, toChild[0], 0);
    else posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, fromChild[1], 1);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);

    std::vector<char*> args;
    for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    pid_t pid = -1;
    const int rc = ::posix_spawnp(&pid, args[0], &fa, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    if (toChild[0] >= 0) ::close(toChild[0]);
    ::close(fromChild[1]);
    if (rc != 0) {
        if (toChild[1] >= 0) ::close(toChild[1]);
        ::close(fromChild[0]);
        return false;
    }
    impl_->pid = pid;
    impl_->in = toChild[1];
    impl_->out = fromChild[0];
    return true;
}

bool ChildProcess::write(const std::string& bytes) {
    if (impl_->in < 0) return false;
    // Writing to a pipe whose reader has gone raises SIGPIPE, which would end the host application.
    // Block it for the duration of the write and swallow it afterwards: a library must not change the
    // signal handling of the program that embeds it.
    sigset_t block, old;
    sigemptyset(&block);
    sigaddset(&block, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &block, &old);
    bool ok = true;
    for (std::size_t done = 0; done < bytes.size() && ok;) {
        const ssize_t n = ::write(impl_->in, bytes.data() + done, bytes.size() - done);
        if (n > 0) done += static_cast<std::size_t>(n);
        else if (n < 0 && errno == EINTR) continue;
        else ok = false;
    }
    sigset_t pending;
    sigpending(&pending);
    if (sigismember(&pending, SIGPIPE)) {
        const timespec zero = {0, 0};
        sigtimedwait(&block, nullptr, &zero);
    }
    pthread_sigmask(SIG_SETMASK, &old, nullptr);
    return ok;
}

int ChildProcess::read(std::string& out, int timeoutMs) {
    if (impl_->out < 0) return -1;
    pollfd p = {impl_->out, POLLIN, 0};
    int rc;
    do rc = ::poll(&p, 1, timeoutMs);
    while (rc < 0 && errno == EINTR);
    if (rc == 0) return 0;
    if (rc < 0) return -1;
    char buf[65536];
    const ssize_t n = ::read(impl_->out, buf, sizeof buf);
    if (n > 0) {
        out.append(buf, static_cast<std::size_t>(n));
        return 1;
    }
    return -1;  // 0 = end of the output
}

void ChildProcess::closeInput() {
    if (impl_->in >= 0) {
        ::close(impl_->in);
        impl_->in = -1;
    }
}

bool ChildProcess::wait(int timeoutMs, int* code) {
    if (impl_->pid < 0) return false;
    if (!impl_->reaped) {
        for (int waited = 0;; waited += 5) {
            const pid_t r = ::waitpid(impl_->pid, &impl_->status, WNOHANG);
            if (r == impl_->pid) { impl_->reaped = true; break; }
            if (r < 0 && errno != EINTR) return false;
            if (waited >= timeoutMs) return false;
            ::usleep(5000);  // polling: a handful of exits per run, no need for a thread
        }
    }
    if (code) *code = WIFEXITED(impl_->status) ? WEXITSTATUS(impl_->status) : -1;
    return true;
}

void ChildProcess::kill() {
    if (impl_->pid < 0 || impl_->reaped) return;
    ::kill(impl_->pid, SIGKILL);
    ::waitpid(impl_->pid, &impl_->status, 0);
    impl_->reaped = true;
}

bool ChildProcess::running() {
    if (impl_->pid < 0 || impl_->reaped) return false;
    const pid_t r = ::waitpid(impl_->pid, &impl_->status, WNOHANG);
    if (r == impl_->pid) { impl_->reaped = true; return false; }
    return true;
}

}  // namespace sillage::detail
