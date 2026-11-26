// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <fcntl.h>
#include <poll.h>
#ifdef __FreeBSD__
#include <libutil.h>
#include <sys/procctl.h>
#else
#include <pty.h>
#endif
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <system_error>

#include "platform/pty.hpp"
#include <dirent.h>
#include <sys/syscall.h>

extern char** environ;  // NOLINT(readability-redundant-declaration,cppcoreguidelines-avoid-non-const-global-variables): POSIX

// POSIX ABI использует int-флаги и variadic syscall/fcntl/ioctl. readdir ниже
// работает с локальным DIR, getenv читает окружение, которое b3ed не меняет;
// sigprocmask вызывается только в единственном потоке ребёнка после fork.
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg,bugprone-signed-bitwise,concurrency-mt-unsafe)
namespace b3ed::platform {
namespace {
Status error(std::string text) {
    const int code = errno;
    text += ": ";
    text += std::error_code(code, std::generic_category()).message();
    return Error{code, std::move(text)};
}
void close_fd(int& fd) {
    if (fd >= 0) ::close(std::exchange(fd, -1));
}
void wake(int fd) {
    const char byte = 0;
    const auto count = ::write(fd, &byte, 1);
    (void)count;
}
bool configure(int fd) {
    return ::fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0 &&
           ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK) >= 0;
}
#ifdef __FreeBSD__
void child_changed([[maybe_unused]] int signal) noexcept {}

// Отдельный reaper владеет только одним терминалом. Редактор не усыновляет чужие
// процессы и не перечисляет PID через procfs. Весь код после fork — без выделения
// памяти и блокировок libc; _Fork не вызывает унаследованные pthread_atfork hooks.
[[noreturn]] void terminal_child(const char* program, char* const* argv, char* const* env,
                                int error_fd, const sigset_t& empty) {
    sigset_t signals;
    ::sigemptyset(&signals);
    for (const int signal : {SIGCHLD, SIGTERM, SIGHUP, SIGTTOU}) ::sigaddset(&signals, signal);
    // FreeBSD отбрасывает SIGCHLD с SIG_DFL даже при блокировке сигнала.
    // Обработчик сохраняет его для sigwaitinfo; после exec shell он сбросится.
    struct sigaction child_action {};
    child_action.sa_handler = child_changed;
    child_action.sa_flags = SA_NOCLDSTOP;
    ::sigemptyset(&child_action.sa_mask);
    int failure = 0;
    if (::sigprocmask(SIG_BLOCK, &signals, nullptr) != 0 ||
        ::sigaction(SIGCHLD, &child_action, nullptr) != 0 ||
        ::procctl(P_PID, static_cast<id_t>(::getpid()), PROC_REAP_ACQUIRE, nullptr) != 0) failure = errno;
    const pid_t shell = failure == 0 ? ::_Fork() : -1;
    if (shell == 0) {
        if (::setpgid(0, 0) == 0 && ::tcsetpgrp(STDIN_FILENO, ::getpid()) == 0) {
            ::sigprocmask(SIG_SETMASK, &empty, nullptr);
            ::execve(program, argv, env);
        }
        failure = errno;
        const auto written = ::write(error_fd, &failure, sizeof(failure));
        (void)written;
        ::_exit(127);
    }
    if (shell < 0) {
        if (failure == 0) failure = errno;
        const auto written = ::write(error_fd, &failure, sizeof(failure));
        (void)written;
        ::_exit(127);
    }
    ::close(error_fd);  // EOF родителю — только после exec shell, а не supervisor
    // Оба процесса пробуют setpgid: независимо от планировщика shell уже в своей
    // foreground-группе до первого чтения. SIGTTOU у supervisor заблокирован.
    ::setpgid(shell, shell);
    ::tcsetpgrp(STDIN_FILENO, shell);
    ::close(STDIN_FILENO);
    ::close(STDOUT_FILENO);
    ::close(STDERR_FILENO);
    int status = 0;
    int exit_code = 127;
    for (;;) {
        const pid_t waited = ::waitpid(-1, &status, WNOHANG);
        if (waited == shell) {
            exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            break;
        }
        if (waited > 0) continue;  // усыновлённый внук завершился раньше shell
        if (waited < 0 && errno != EINTR) break;
        const int signal = ::sigwaitinfo(&signals, nullptr);
        if (signal == SIGTERM || signal == SIGHUP) {
            exit_code = 128 + signal;
            break;
        }
        if (signal < 0 && errno != EINTR) break;
    }
    struct procctl_reaper_kill kill {};
    kill.rk_sig = SIGKILL;
    ::procctl(P_PID, static_cast<id_t>(::getpid()), PROC_REAP_KILL, &kill);
    // Убираем также осиротевших внуков. Никакого waitpid(-1) в самом редакторе.
    while (::waitpid(-1, &status, 0) >= 0 || errno == EINTR) {}
    ::_exit(exit_code);
}
#endif
}  // namespace
struct Pty::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    int master = -1;
    int cancel_read = -1;
    int cancel_write = -1;
    pid_t pid = -1;
    bool terminated = false;
    ~Impl() {
        close_fd(master);
        close_fd(cancel_read);
        close_fd(cancel_write);
    }
};
Pty::Pty(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Pty::~Pty() {
    terminate();
    if (impl_->pid > 0) {
        int status = 0;
        while (::waitpid(impl_->pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
}

Result<std::unique_ptr<Pty>> Pty::start(const ProcessOptions& options, int rows, int columns) {
    if (options.argv.empty() || rows < 1 || columns < 1 || rows > 500 || columns > 1000)
        return Error{0, "Invalid terminal dimensions or command"};
    const auto executable = find_executable(options.argv.front());
    if (!executable) return Error{kErrorNotFound, "Terminal shell was not found"};
    // Всё выделение памяти — до fork: в многопоточном процессе ребёнок делает
    // только async-signal-safe вызовы, затем execve или _exit.
    auto arguments = options.argv;
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (auto& arg : arguments) {
        if (arg.find('\0') != std::string::npos) return Error{0, "Invalid terminal argument"};
        argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    std::vector<std::string> environment;
    for (char* const* entry = environ; *entry; ++entry) {
        const std::string_view value(*entry);
        bool replaced = false;
        for (const auto& [name, contents] : options.env) {
            (void)contents;
            if (value.starts_with(name + "=")) replaced = true;
        }
        if (!replaced) environment.emplace_back(value);
    }
    for (const auto& [name, value] : options.env) {
        if (name.empty() || name.find_first_of("=\0", 0, 2) != std::string::npos ||
            value.find('\0') != std::string::npos)
            return Error{0, "Invalid terminal environment"};
        environment.push_back(name);
        environment.back().push_back('=');
        environment.back() += value;
    }
    std::vector<char*> env;
    env.reserve(environment.size());
    for (auto& entry : environment) env.push_back(entry.data());
    env.push_back(nullptr);
    const std::string program = executable->string();
    const std::string cwd = options.cwd.string();
    if (cwd.find('\0') != std::string::npos) return Error{0, "Invalid terminal directory"};
    auto impl = std::make_unique<Impl>();
    int cancel[2] = {-1, -1};
    if (::pipe2(cancel, O_CLOEXEC | O_NONBLOCK) < 0) return error("Cannot create terminal wake pipe").error();
    impl->cancel_read = cancel[0];
    impl->cancel_write = cancel[1];
    // Ошибки chdir/exec возвращаются родителю отдельным CLOEXEC-каналом.
    int exec_error[2] = {-1, -1};
    if (::pipe2(exec_error, O_CLOEXEC) < 0) return error("Cannot create terminal launch pipe").error();
    winsize size{};
    size.ws_row = static_cast<unsigned short>(rows);
    size.ws_col = static_cast<unsigned short>(columns);
    struct sigaction defaults{};
    defaults.sa_handler = SIG_DFL;
    ::sigemptyset(&defaults.sa_mask);
    sigset_t empty{};
    ::sigemptyset(&empty);
    const long descriptor_limit = ::sysconf(_SC_OPEN_MAX);
    const char* program_data = program.c_str();
    const char* directory_data = cwd.c_str();
    const bool has_directory = !cwd.empty();
    char* const* argument_data = argv.data();
    char* const* environment_data = env.data();
    const pid_t pid = ::forkpty(&impl->master, nullptr, nullptr, &size);
    if (pid == 0) {
        ::close(exec_error[0]);
        ::sigprocmask(SIG_SETMASK, &empty, nullptr);
        for (int const signal :
             {SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGPIPE, SIGTSTP, SIGTTIN, SIGTTOU})
            ::sigaction(signal, &defaults, nullptr);
#ifdef __FreeBSD__
        // Supervisor сам не делает exec: чужие fd нужно закрыть, а не только
        // пометить CLOEXEC. Единственное исключение — канал ошибки запуска shell.
        const auto error_fd = static_cast<unsigned>(exec_error[1]);
        const bool lower_closed = error_fd <= 3U || ::close_range(3U, error_fd - 1U, 0) == 0;
        const bool upper_closed = ::close_range(error_fd + 1U, ~0U, 0) == 0;
        if (!lower_closed || !upper_closed) {
            for (int fd = 3; fd < descriptor_limit; ++fd)
                if (fd != exec_error[1]) ::close(fd);
        }
#elif defined(SYS_close_range)
        if (::syscall(SYS_close_range, 3U, ~0U, 4U) < 0)  // CLOSE_RANGE_CLOEXEC
            for (int fd = 3; fd < descriptor_limit; ++fd) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#else
        for (int fd = 3; fd < descriptor_limit; ++fd) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
        if (!has_directory || ::chdir(directory_data) == 0) {
#ifdef __FreeBSD__
            terminal_child(program_data, argument_data, environment_data, exec_error[1], empty);
#else
            ::execve(program_data, argument_data, environment_data);
#endif
        }
        const int code = errno;
        const auto count = ::write(exec_error[1], &code, sizeof code);
        (void)count;
        ::_exit(127);
    }
    ::close(exec_error[1]);
    if (pid < 0) {
        ::close(exec_error[0]);
        return error("Cannot create terminal process").error();
    }
    impl->pid = pid;
    auto result = std::unique_ptr<Pty>(new Pty(std::move(impl)));
    int code = 0;
    ssize_t count = 0;
    for (;;) {
        count = ::read(exec_error[0], &code, sizeof code);
        if (count >= 0 || errno != EINTR) break;
    }
    ::close(exec_error[0]);
    if (count > 0) {
        std::string message = "Cannot start terminal: ";
        message += std::error_code(code, std::generic_category()).message();
        return Error{code, std::move(message)};
    }
    if (!configure(result->impl_->master)) return error("Cannot configure terminal PTY").error();
    return result;
}
Result<std::size_t> Pty::read(std::span<char> buffer, const std::stop_token& stop) {
    const std::stop_callback cancelled(stop, [this] { wake(impl_->cancel_write); });
    for (;;) {
        // После stop дочитываем уже принятые байты: waitid мог заметить завершение
        // раньше, чем читатель обработал последний кадр быстрого процесса.
        const auto count = ::read(impl_->master, buffer.data(), buffer.size());
        if (count > 0) return static_cast<std::size_t>(count);
        if (count == 0 || (count < 0 && errno == EIO)) return std::size_t{0};
        if (errno == EINTR) continue;
        if (errno != EAGAIN) return error("Cannot read terminal").error();
        if (stop.stop_requested()) return std::size_t{0};
        pollfd descriptors[] = {{impl_->master, POLLIN, 0}, {impl_->cancel_read, POLLIN, 0}};
        if (::poll(descriptors, 2, -1) < 0 && errno != EINTR)
            return error("Cannot poll terminal").error();
    }
}
Status Pty::write(std::string_view bytes, const std::stop_token& stop) {
    const std::stop_callback cancelled(stop, [this] { wake(impl_->cancel_write); });
    while (!bytes.empty() && !stop.stop_requested()) {
        const auto count = ::write(impl_->master, bytes.data(), bytes.size());
        if (count > 0) {
            bytes.remove_prefix(static_cast<std::size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && errno != EAGAIN) return error("Cannot write terminal");
        pollfd descriptors[] = {{impl_->master, POLLOUT, 0}, {impl_->cancel_read, POLLIN, 0}};
        if (::poll(descriptors, 2, -1) < 0 && errno != EINTR)
            return error("Cannot poll terminal input");
    }
    return stop.stop_requested() ? Status(Error{kErrorCancelled, "Terminal closed"}) : Status{};
}
Status Pty::resize(int rows, int columns) {
    winsize size{};
    size.ws_row = static_cast<unsigned short>(std::clamp(rows, 1, 500));
    size.ws_col = static_cast<unsigned short>(std::clamp(columns, 1, 1000));
    if (::ioctl(impl_->master, TIOCSWINSZ, &size) < 0) return error("Cannot resize terminal");
    return {};
}
void Pty::terminate() {
    if (impl_->pid <= 0 || impl_->terminated) return;
    impl_->terminated = true;
#ifdef __FreeBSD__
    // pid supervisor удерживается через WNOWAIT. Он завершит собственное дерево
    // через PROC_REAP_KILL, включая фоновые группы и потомков с новой сессией.
    ::kill(impl_->pid, SIGTERM);
#else
    const pid_t foreground = ::tcgetpgrp(impl_->master);
    bool pidfds = false;
#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
    // Обычные задания shell создают свои process groups, но остаются в сессии
    // PTY. pidfd исключает убийство чужого процесса при повторном использовании PID.
    // Лидер удерживается zombie до деструктора, поэтому id сессии не переиспользуется.
    if (DIR* directory = ::opendir("/proc")) {
        while (const dirent* entry = ::readdir(directory)) {
            pid_t candidate = 0;
            const std::string_view name(entry->d_name);
            const auto parsed = std::from_chars(name.data(), name.data() + name.size(), candidate);
            if (parsed.ec != std::errc() || parsed.ptr != name.data() + name.size() ||
                candidate <= 0)
                continue;
            const int descriptor = static_cast<int>(::syscall(SYS_pidfd_open, candidate, 0));
            if (descriptor >= 0) {
                pidfds = true;
                if (::getsid(candidate) == impl_->pid)
                    ::syscall(SYS_pidfd_send_signal, descriptor, SIGKILL, nullptr, 0);
                ::close(descriptor);
            }
        }
        ::closedir(directory);
    }
#endif
    if (!pidfds && foreground > 0 && foreground != impl_->pid && ::getsid(foreground) == impl_->pid)
        ::kill(-foreground, SIGKILL);
    ::kill(-impl_->pid, SIGHUP);
    ::kill(-impl_->pid, SIGKILL);
#endif
}
int Pty::wait() {
    siginfo_t information{};
    for (;;) {
        if (::waitid(P_PID, static_cast<id_t>(impl_->pid), &information, WEXITED | WNOWAIT) == 0)
            return information.si_code == CLD_EXITED ? information.si_status
                                                     : 128 + information.si_status;
        if (errno != EINTR) return -1;
    }
}
ProcessOptions default_terminal_options(const std::filesystem::path& cwd) {
    ProcessOptions options;
    const char* shell = std::getenv("SHELL");
    options.argv = {shell && *shell ? shell : "/bin/sh"};
    options.cwd = cwd;
    options.env = {
        {"TERM", "xterm-256color"},
        {"COLORTERM", "truecolor"},
        {"TERM_PROGRAM", "b3ed"},
    };
    if (!cwd.empty()) options.env.emplace_back("PWD", cwd.string());
    return options;
}
}  // namespace b3ed::platform

// NOLINTEND(cppcoreguidelines-pro-type-vararg,bugprone-signed-bitwise,concurrency-mt-unsafe)
