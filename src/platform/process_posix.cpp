// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <format>
#include <mutex>
#include <system_error>

#include "platform/fs.hpp"
#include "platform/process.hpp"

extern char** environ;  // NOLINT(readability-redundant-declaration,cppcoreguidelines-avoid-non-const-global-variables): POSIX

namespace b3ed::platform {
namespace {

// Дескриптор, закрывающийся сам.
class Fd {
public:
    Fd() = default;
    explicit Fd(int fd) noexcept : fd_(fd) {}
    Fd(Fd&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
    Fd& operator=(Fd&& o) noexcept {
        if (this != &o) {
            reset();
            fd_ = std::exchange(o.fd_, -1);
        }
        return *this;
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); }

    int get() const noexcept { return fd_; }
    explicit operator bool() const noexcept { return fd_ >= 0; }
    void reset() noexcept {
        if (fd_ >= 0) ::close(std::exchange(fd_, -1));
    }

private:
    int fd_ = -1;
};

struct Pipe {
    Fd read;
    Fd write;
};

Result<Pipe> make_pipe() {
    std::array<int, 2> fds{};
    if (::pipe2(fds.data(), O_CLOEXEC) != 0) return Error{errno, std::format("cannot create a pipe: {}", std::system_category().message(errno))};
    return Pipe{Fd(fds[0]), Fd(fds[1])};
}

void set_nonblocking(int fd) {
    const int flags = ::fcntl(fd, F_GETFL);  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API
    if (flags >= 0) (void)::fcntl(fd, F_SETFL, static_cast<unsigned>(flags) | static_cast<unsigned>(O_NONBLOCK));  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX API
}

// Запись в канал, который закрыл читатель, иначе убила бы редактор сигналом SIGPIPE.
void ignore_sigpipe() {
    static std::once_flag once;
    std::call_once(once, [] { (void)::signal(SIGPIPE, SIG_IGN); });
}

// Окружение потомка: унаследованное + замены.
std::vector<std::string> child_env(const ProcessOptions& options) {
    std::vector<std::string> env;
    for (char* const* e = environ; e && *e; ++e) {  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): массив C
        const std::string_view entry(*e);
        const std::string_view name = entry.substr(0, entry.find('='));
        const bool replaced = std::ranges::any_of(options.env, [&](const auto& kv) { return kv.first == name; });
        if (!replaced) env.emplace_back(entry);
    }
    for (const auto& [name, value] : options.env) {
        std::string entry = name;
        entry += '=';
        entry += value;
        env.push_back(std::move(entry));
    }
    return env;
}

std::vector<char*> c_strings(std::vector<std::string>& strings) {
    std::vector<char*> out;
    out.reserve(strings.size() + 1);
    for (std::string& s : strings) out.push_back(s.data());
    out.push_back(nullptr);
    return out;
}

}  // namespace

Result<ProcessOutput> run_process(const ProcessOptions& options, std::string_view input, const std::stop_token& stop,
                                  std::size_t output_limit) {
    if (options.argv.empty()) return Error{0, "run_process: no program"};
    ignore_sigpipe();
    auto in = make_pipe();
    auto out = make_pipe();
    auto err = make_pipe();
    if (!in) return Error{in.error()};
    if (!out) return Error{out.error()};
    if (!err) return Error{err.error()};

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in->read.get(), STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out->write.get(), STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err->write.get(), STDERR_FILENO);
    // Чужие дескрипторы без O_CLOEXEC (соединение с X-сервером и т. п.) потомку не нужны.
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);
#endif
    if (!options.cwd.empty()) posix_spawn_file_actions_addchdir_np(&actions, options.cwd.c_str());
    std::vector<std::string> args = options.argv;
    std::vector<std::string> env = child_env(options);
    const std::vector<char*> argv = c_strings(args);
    const std::vector<char*> envp = c_strings(env);
    pid_t pid = 0;
    const int rc = ::posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) {
        if (rc == ENOENT) return Error{kErrorNotFound, std::format("'{}' is not installed (not found in PATH)", options.argv[0])};
        return Error{rc, std::format("cannot run '{}': {}", options.argv[0], std::system_category().message(rc))};
    }
    // Концы потомка в родителе не нужны: иначе конец вывода (EOF) не наступит.
    in->read.reset();
    out->write.reset();
    err->write.reset();
    set_nonblocking(in->write.get());
    if (input.empty()) in->write.reset();

    ProcessOutput result;
    bool cancelled = false;
    bool too_big = false;
    std::array<char, 65536> buf{};
    while (out->read || err->read) {
        std::array<pollfd, 3> fds{};
        nfds_t n = 0;
        const auto add = [&](const Fd& fd, short events) {
            if (fd) fds[n++] = pollfd{.fd = fd.get(), .events = events, .revents = 0};
        };
        add(out->read, POLLIN);
        add(err->read, POLLIN);
        add(in->write, POLLOUT);
        const int ready = ::poll(fds.data(), n, 100);  // 100 мс — проверить отмену
        if (stop.stop_requested()) {
            cancelled = true;
            break;
        }
        if (ready < 0 && errno != EINTR) break;
        for (nfds_t i = 0; i < n; ++i) {
            if (fds[i].revents == 0) continue;
            if (fds[i].fd == in->write.get()) {
                const ssize_t w = ::write(in->write.get(), input.data(), input.size());
                if (w > 0) input.remove_prefix(static_cast<std::size_t>(w));
                if ((w < 0 && errno != EAGAIN && errno != EINTR) || input.empty()) in->write.reset();
                continue;
            }
            Fd& fd = fds[i].fd == out->read.get() ? out->read : err->read;
            std::string& sink = fds[i].fd == out->read.get() ? result.out : result.err;
            const ssize_t r = ::read(fd.get(), buf.data(), buf.size());
            if (r > 0) {
                sink.append(buf.data(), static_cast<std::size_t>(r));
                if (result.out.size() + result.err.size() > output_limit) too_big = true;
            } else if (r == 0 || (errno != EAGAIN && errno != EINTR)) {
                fd.reset();
            }
        }
        if (too_big) break;
    }
    if (cancelled || too_big) ::kill(pid, SIGKILL);
    in->write.reset();
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (cancelled) return Error{kErrorCancelled, "cancelled"};
    if (too_big) return Error{0, std::format("'{}': output is larger than {} bytes", options.argv[0], output_limit)};
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return result;
}

}  // namespace b3ed::platform
