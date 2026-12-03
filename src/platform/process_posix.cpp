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
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
#include <system_error>

#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "platform/owned_process.hpp"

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

Result<Child> spawn_child(const ProcessOptions& options, bool own_group = false, int launch_gate = -1, int launch_status = -1) {
    if (options.argv.empty()) return Error{0, "no program to run"};
    ignore_sigpipe();
    auto in = make_pipe();
    auto out = make_pipe();
    auto err = make_pipe();
    if (!in) return Error{in.error()};
    if (!out) return Error{out.error()};
    if (!err) return Error{err.error()};

    posix_spawn_file_actions_t actions;
    const int initialized_actions = ::posix_spawn_file_actions_init(&actions);
    if (initialized_actions != 0) return Error{initialized_actions, "Cannot initialize process file actions"};
    int configured_actions = ::posix_spawn_file_actions_adddup2(&actions, in->read.get(), STDIN_FILENO);
    if (configured_actions == 0) configured_actions = ::posix_spawn_file_actions_adddup2(&actions, out->write.get(), STDOUT_FILENO);
    if (configured_actions == 0) configured_actions = ::posix_spawn_file_actions_adddup2(&actions, err->write.get(), STDERR_FILENO);
    if (configured_actions == 0 && launch_gate >= 0) configured_actions = ::posix_spawn_file_actions_adddup2(&actions, launch_gate, 3);
    if (configured_actions == 0 && launch_status >= 0) configured_actions = ::posix_spawn_file_actions_adddup2(&actions, launch_status, 4);
    // Чужие дескрипторы без O_CLOEXEC (соединение с X-сервером и т. п.) потомку не нужны.
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    if (configured_actions == 0) configured_actions = ::posix_spawn_file_actions_addclosefrom_np(&actions, launch_gate >= 0 ? 5 : STDERR_FILENO + 1);
#endif
    if (configured_actions == 0 && !options.cwd.empty()) configured_actions = ::posix_spawn_file_actions_addchdir_np(&actions, options.cwd.c_str());
    if (configured_actions != 0) {
        ::posix_spawn_file_actions_destroy(&actions);
        return Error{configured_actions, "Cannot configure process file actions"};
    }
    std::vector<std::string> args = options.argv;
    std::vector<std::string> env = child_env(options);
    const std::vector<char*> argv = c_strings(args);
    const std::vector<char*> envp = c_strings(env);
    posix_spawnattr_t attributes;
    const int initialized = ::posix_spawnattr_init(&attributes);
    if (initialized != 0) {
        ::posix_spawn_file_actions_destroy(&actions);
        return Error{initialized, "Cannot initialize process attributes"};
    }
    int configured = 0;
    if (own_group) {
        configured = ::posix_spawnattr_setpgroup(&attributes, 0);
        if (configured == 0) configured = ::posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    }
    pid_t pid = 0;
    const int rc = configured != 0 ? configured : ::posix_spawnp(&pid, argv[0], &actions, &attributes, argv.data(), envp.data());
    ::posix_spawnattr_destroy(&attributes);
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

namespace {
// Лидер остаётся нашим ребёнком (WNOWAIT) до последнего kill группы: его pid не
// может быть повторно использован чужим процессом между проверкой и завершением.
class ProcessGroup {
public:
    ProcessGroup(pid_t pid, const std::shared_ptr<ProcessControl>& control) : pid_(pid), binding_(control, [pid] {
        ::kill(-pid, SIGKILL); ::kill(pid, SIGKILL);
    }) {}
    ProcessGroup(const ProcessGroup&) = delete;
    ProcessGroup& operator=(const ProcessGroup&) = delete;
    ProcessGroup(ProcessGroup&&) = delete;
    ProcessGroup& operator=(ProcessGroup&&) = delete;
    ~ProcessGroup() {
        terminate();
        binding_.reset();  // до waitpid: после reap pid может принадлежать другому процессу
        int status = 0;
        while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {}
    }
    void terminate() const {
        ::kill(-pid_, SIGKILL);
        ::kill(pid_, SIGKILL);  // лидер мог самостоятельно сменить группу
    }
private:
    pid_t pid_;
    ProcessBinding binding_;
};
}

Result<ProcessOutput> run_owned_process(const ProcessOptions& options, std::string_view input,
    std::chrono::steady_clock::time_point deadline, std::size_t output_limit, const std::function<bool()>& cancelled,
    std::shared_ptr<ProcessControl> control) {
    using Clock = std::chrono::steady_clock;
    if (options.argv.empty()) return Error{0, "No program to run"};
    if (!control) control = std::make_shared<ProcessControl>();
    const auto check = [&]() -> Status {
        if ((cancelled && cancelled()) || control->cancelled()) return Error{kErrorCancelled, "Process operation cancelled"};
        if (Clock::now() >= deadline) return Error{kErrorProcessTimeout, "Process operation timed out"};
        return {};
    };
    if (const auto ready = check(); !ready) return ready.error();
    if (!options.cwd.empty()) {
        std::error_code error;
        if (!std::filesystem::is_directory(options.cwd, error))
            return Error{error ? error.value() : ENOENT, "Process working directory is unavailable"};
    }
    if (const auto ready = check(); !ready) return ready.error();
    const auto executable = fs::executable_path();
    if (!executable) return executable.error();
    auto gate = make_pipe(); if (!gate) return gate.error();
    auto status = make_pipe(); if (!status) return status.error();
    auto launch = options;
    launch.argv.insert(launch.argv.begin(), "--process-launcher");
    launch.argv.insert(launch.argv.begin(), fs::to_utf8(*executable));
    auto child = spawn_child(launch, true, gate->read.get(), status->write.get());
    if (!child) return child.error();
    const ProcessGroup group(child->pid, control);
    gate->read.reset(); status->write.reset();
    // До регистрации владельца launcher не запускает пользовательский argv.
    // При выходе родителя до регистрации EOF на gate завершит только launcher.
    const char go = 'R';
    const auto allowed = ::write(gate->write.get(), &go, 1); gate->write.reset();
    if (allowed != 1) return Error{control->cancelled() ? kErrorCancelled : errno, "Cannot release process launcher"};
    set_nonblocking(child->in.get());
    set_nonblocking(child->out.get());
    set_nonblocking(child->err.get());
    if (input.empty()) child->in.reset();
    ProcessOutput result;
    bool exited = false;
    bool started = false;
    std::array<char, sizeof(int)> launch_bytes{};
    std::size_t launch_size = 0;
    std::array<char, 65536> buffer{};
    for (;;) {
        if (const auto ready = check(); !ready) return ready.error();
        if (!exited) {
            siginfo_t info{};
            if (::waitid(P_PID, static_cast<id_t>(child->pid), &info, WEXITED | WNOHANG | WNOWAIT) != 0) {
                if (errno != EINTR) return Error{errno, "Cannot observe process exit"};
            } else if (info.si_pid != 0) {
                exited = true;
                result.exit_code = info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status;
                // Завершение лидера не оставляет фоновые дочерние программы: убиваем
                // группу и дочитываем уже записанные байты до EOF.
                group.terminate(); child->in.reset();
            }
        }
        if (exited && !child->out && !child->err && !status->read) break;
        std::array<pollfd, 4> descriptors{};
        nfds_t count = 0;
        const auto add = [&](const Fd& fd, short events) {
            if (fd) descriptors[count++] = {.fd = fd.get(), .events = events, .revents = 0};
        };
        add(child->out, POLLIN); add(child->err, POLLIN); add(child->in, POLLOUT);
        add(status->read, POLLIN);
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        const int timeout = static_cast<int>(std::clamp<std::int64_t>(remaining, 0, 50));
        const int ready = ::poll(descriptors.data(), count, timeout);
        if (ready < 0 && errno != EINTR) return Error{errno, "Cannot wait for process I/O"};
        if (ready <= 0) continue;
        for (nfds_t i = 0; i < count; ++i) {
            const auto& descriptor = descriptors[i];
            if (descriptor.revents == 0) continue;
            if (descriptor.fd == status->read.get()) {
                const auto received = ::read(status->read.get(), launch_bytes.data() + launch_size, launch_bytes.size() - launch_size);
                if (received > 0) {
                    launch_size += static_cast<std::size_t>(received);
                    if (launch_size == launch_bytes.size()) {
                        int code = 0; std::memcpy(&code, launch_bytes.data(), sizeof(code)); launch_size = 0;
                        if (code != 0) return Error{code == ENOENT ? kErrorNotFound : code, "Cannot execute process program"};
                        started = true;
                    }
                } else if (received == 0) {
                    status->read.reset();
                    if (!started || launch_size != 0) return Error{0, "Process launcher stopped before exec"};
                } else if (errno != EINTR) {
                    return Error{errno, "Cannot read process launch status"};
                }
                continue;
            }
            if (descriptor.fd == child->in.get()) {
                const auto written = ::write(child->in.get(), input.data(), std::min(input.size(), buffer.size()));
                if (written > 0) input.remove_prefix(static_cast<std::size_t>(written));
                if (input.empty() || written == 0 || (written < 0 && errno != EAGAIN && errno != EINTR)) child->in.reset();
                continue;
            }
            auto& fd = descriptor.fd == child->out.get() ? child->out : child->err;
            auto& sink = descriptor.fd == child->out.get() ? result.out : result.err;
            const auto received = ::read(fd.get(), buffer.data(), buffer.size());
            if (received > 0) {
                const auto size = static_cast<std::size_t>(received);
                if (size > output_limit - result.out.size() - result.err.size())
                    return Error{kErrorProcessOutputLimit, "Process output exceeded max_output_bytes"};
                sink.append(buffer.data(), size);
            } else if (received == 0) {
                fd.reset();
            } else if (errno != EINTR && errno != EAGAIN) {
                return Error{errno, "Cannot read process output"};
            }
        }
    }
    return result;
}

int run_process_launcher(int argc, char* const* argv) {
    if (argc < 3) return 125;
    char go = 0;
    auto count = ::read(3, &go, 1);
    while (count < 0 && errno == EINTR) count = ::read(3, &go, 1);
    ::close(3);
    if (count != 1 || go != 'R') return 125;
    int code = 0;
    if (::fcntl(4, F_SETFD, FD_CLOEXEC) < 0) code = errno;  // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX
    if (code == 0) {
        const auto ready = ::write(4, &code, sizeof(code));
        if (!std::cmp_equal(ready, sizeof(code))) return 125;
        (void)::signal(SIGPIPE, SIG_DFL);
        ::execvp(argv[2], argv + 2);  // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic): argv C API
        code = errno;
    }
    const auto failed = ::write(4, &code, sizeof(code)); (void)failed;
    return 127;
}

// --------------------------------------------------------------------- Process

struct Process::Impl {
    pid_t pid = 0;
    Fd in;
    std::mutex write_mutex;
    std::mutex lifecycle_mutex;
    bool group_owned = true;  // lifecycle_mutex: PID не освобождён, группу ещё можно убить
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
            // Удерживаем PID до убийства потомков: повторный kill не должен попасть
            // в чужую группу после повторного использования номера процесса.
            siginfo_t status{};
            int result = ::waitid(P_PID, static_cast<id_t>(pid), &status, WEXITED | WNOWAIT);
            while (result < 0 && errno == EINTR)
                result = ::waitid(P_PID, static_cast<id_t>(pid), &status, WEXITED | WNOWAIT);
            int code = 125;
            if (result == 0) code = status.si_code == CLD_EXITED ? status.si_status : 128 + status.si_status;
            {
                const std::scoped_lock lock(lifecycle_mutex);
                if (result == 0) {
                    ::kill(-pid, SIGKILL);  // потомок ещё может держать stdin
                    int reaped = 0;
                    while (::waitpid(pid, &reaped, 0) < 0 && errno == EINTR) {
                    }
                }
                group_owned = false;
            }
            running = false;
            if (on_exit && !stop.stop_requested()) on_exit(code);
        }
    }
};

Result<std::unique_ptr<Process>> Process::start(const ProcessOptions& options, Output on_stdout, Output on_stderr,
                                                Exit on_exit) {
    auto child = spawn_child(options, true);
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
    const std::scoped_lock lock(impl_->lifecycle_mutex);
    if (!impl_->group_owned) return;
    ::kill(-impl_->pid, SIGKILL);
    ::kill(impl_->pid, SIGKILL);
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
