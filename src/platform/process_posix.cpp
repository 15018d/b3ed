// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <csignal>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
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

// Запущенный потомок и наши концы его каналов.
struct Child {
    pid_t pid = 0;
    Fd in;   // stdin потомка (пишем)
    Fd out;  // stdout (читаем)
    Fd err;  // stderr (читаем)
};

Result<Child> spawn_child(const ProcessOptions& options) {
    if (options.argv.empty()) return Error{0, "no program to run"};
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
    // Концы потомка в родителе закрываются здесь (in->read и т. п. уходят вместе с Pipe):
    // иначе конец вывода (EOF) не наступит.
    return Child{pid, std::move(in->write), std::move(out->read), std::move(err->read)};
}

}  // namespace

Result<ProcessOutput> run_process(const ProcessOptions& options, std::string_view input, const std::stop_token& stop,
                                  std::size_t output_limit) {
    auto child = spawn_child(options);
    if (!child) return Error{child.error()};
    const pid_t pid = child->pid;
    Fd in_write = std::move(child->in);
    Fd out_read = std::move(child->out);
    Fd err_read = std::move(child->err);
    set_nonblocking(in_write.get());
    if (input.empty()) in_write.reset();

    ProcessOutput result;
    bool cancelled = false;
    bool too_big = false;
    std::array<char, 65536> buf{};
    while (out_read || err_read) {
        std::array<pollfd, 3> fds{};
        nfds_t n = 0;
        const auto add = [&](const Fd& fd, short events) {
            if (fd) fds[n++] = pollfd{.fd = fd.get(), .events = events, .revents = 0};
        };
        add(out_read, POLLIN);
        add(err_read, POLLIN);
        add(in_write, POLLOUT);
        const int ready = ::poll(fds.data(), n, 100);  // 100 мс — проверить отмену
        if (stop.stop_requested()) {
            cancelled = true;
            break;
        }
        if (ready < 0 && errno != EINTR) break;
        for (nfds_t i = 0; i < n; ++i) {
            if (fds[i].revents == 0) continue;
            if (fds[i].fd == in_write.get()) {
                const ssize_t w = ::write(in_write.get(), input.data(), input.size());
                if (w > 0) input.remove_prefix(static_cast<std::size_t>(w));
                if ((w < 0 && errno != EAGAIN && errno != EINTR) || input.empty()) in_write.reset();
                continue;
            }
            Fd& fd = fds[i].fd == out_read.get() ? out_read : err_read;
            std::string& sink = fds[i].fd == out_read.get() ? result.out : result.err;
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
    in_write.reset();
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (cancelled) return Error{kErrorCancelled, "cancelled"};
    if (too_big) return Error{0, std::format("'{}': output is larger than {} bytes", options.argv[0], output_limit)};
    result.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return result;
}

// --------------------------------------------------------------------- Process

struct Process::Impl {
    pid_t pid = 0;
    Fd in;
    std::mutex write_mutex;
    std::atomic<bool> running{true};
    std::atomic<int> open_outputs{2};  // stdout и stderr: оба закрылись — процесс ждём
    Exit on_exit;
    std::jthread out_reader;
    std::jthread err_reader;

    // Поток чтения: данные — колбэком; конец вывода — забрать код выхода (последний из двух).
    void read_loop(const std::stop_token& stop, Fd fd, const Output& sink) {
        std::array<char, 65536> buf{};
        while (!stop.stop_requested()) {
            pollfd p{.fd = fd.get(), .events = POLLIN, .revents = 0};
            const int ready = ::poll(&p, 1, 100);  // 100 мс — проверить остановку
            if (ready < 0 && errno != EINTR) break;
            if (ready <= 0) continue;
            const ssize_t r = ::read(fd.get(), buf.data(), buf.size());
            if (r > 0) {
                if (sink) sink(std::string_view(buf.data(), static_cast<std::size_t>(r)));
                continue;
            }
            if (r < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            break;  // конец вывода
        }
        if (open_outputs.fetch_sub(1) == 1) {
            int status = 0;
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            running = false;
            if (on_exit && !stop.stop_requested())
                on_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
        }
    }
};

Result<std::unique_ptr<Process>> Process::start(const ProcessOptions& options, Output on_stdout, Output on_stderr,
                                                Exit on_exit) {
    auto child = spawn_child(options);
    if (!child) return Error{child.error()};
    auto impl = std::make_unique<Impl>();
    impl->pid = child->pid;
    impl->in = std::move(child->in);
    impl->on_exit = std::move(on_exit);
    Impl* raw = impl.get();
    raw->out_reader = std::jthread([raw, fd = std::move(child->out), sink = std::move(on_stdout)](
                                       const std::stop_token& st) mutable { raw->read_loop(st, std::move(fd), sink); });
    raw->err_reader = std::jthread([raw, fd = std::move(child->err), sink = std::move(on_stderr)](
                                       const std::stop_token& st) mutable { raw->read_loop(st, std::move(fd), sink); });
    return std::unique_ptr<Process>(new Process(std::move(impl)));
}

Process::Process(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Process::~Process() {
    kill();
    impl_->out_reader.request_stop();
    impl_->err_reader.request_stop();
    impl_->out_reader = {};  // join
    impl_->err_reader = {};
    if (impl_->running) {  // потоки остановлены раньше конца вывода — забрать процесс самим
        int status = 0;
        while (::waitpid(impl_->pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
}

Status Process::write(std::string_view data) {
    const std::scoped_lock lock(impl_->write_mutex);
    if (!impl_->in) return Error{EPIPE, "the process input is closed"};
    while (!data.empty()) {
        const ssize_t w = ::write(impl_->in.get(), data.data(), data.size());
        if (w < 0) {
            if (errno == EINTR) continue;
            return Error{errno, std::format("cannot write to the process: {}", std::system_category().message(errno))};
        }
        data.remove_prefix(static_cast<std::size_t>(w));
    }
    return {};
}

void Process::close_stdin() {
    const std::scoped_lock lock(impl_->write_mutex);
    impl_->in.reset();
}

void Process::kill() {
    if (impl_->running) ::kill(impl_->pid, SIGKILL);
}

bool Process::running() const { return impl_->running; }

std::optional<std::filesystem::path> find_executable(std::string_view name) {
    if (name.find('/') != std::string_view::npos) {
        if (::access(std::string(name).c_str(), X_OK) == 0) return std::filesystem::path(name);
        return std::nullopt;
    }
    const char* path = std::getenv("PATH");  // NOLINT(concurrency-mt-unsafe): только чтение
    std::string_view dirs = path ? path : "/usr/local/bin:/usr/bin:/bin";
    while (!dirs.empty()) {
        const std::size_t colon = dirs.find(':');
        const std::string_view dir = dirs.substr(0, colon);
        dirs = colon == std::string_view::npos ? std::string_view() : dirs.substr(colon + 1);
        if (dir.empty()) continue;
        std::filesystem::path candidate = std::filesystem::path(dir) / std::string(name);
        std::error_code ec;
        if (::access(candidate.c_str(), X_OK) == 0 && !std::filesystem::is_directory(candidate, ec)) return candidate;
    }
    return std::nullopt;
}

}  // namespace b3ed::platform
