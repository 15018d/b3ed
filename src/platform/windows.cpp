// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Win32-граница: UTF-16, явный список наследуемых HANDLE и владение деревом процессов.
#include "platform/windows.hpp"

#include <algorithm>
#include <array>
#include <cwchar>
#include <map>
#include <vector>

#include "platform/fs.hpp"

namespace b3ed::platform::win {
Error error(std::string_view what, DWORD code) {
    std::array<wchar_t, 2048> buffer{};
    const DWORD size = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                      nullptr, code, 0, buffer.data(),
                                      static_cast<DWORD>(buffer.size()), nullptr);
    auto message = utf8({buffer.data(), size});
    while (!message.empty() && (message.back() == '\r' || message.back() == '\n')) message.pop_back();
    if (message.empty()) message = "Windows error " + std::to_string(code);
    return {static_cast<int>(code), std::string(what) + ": " + message};
}
Result<std::wstring> wide(std::string_view text) {
    if (text.find('\0') != std::string_view::npos || text.size() > INT_MAX)
        return Error{0, "Invalid UTF-8 argument"};
    if (text.empty()) return std::wstring{};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (!size) return error("Invalid UTF-8 text");
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        result.data(), size);
    return result;
}
std::string utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int size =
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (!size) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        result.data(), size, nullptr, nullptr);
    return result;
}
std::optional<std::filesystem::path> environment_path(const wchar_t* name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size) return std::nullopt;
    std::wstring value(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), size);
    if (!written || written >= size) return std::nullopt;
    value.resize(written);
    return std::filesystem::path(value);
}
std::wstring quote_argument(std::wstring_view argument) {
    // Правила CommandLineToArgvW / CRT, включая кавычки и завершающие backslash.
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t ch : argument) {
        if (ch == L'\\') {
            ++slashes;
            continue;
        }
        result.append(ch == L'"' ? (slashes * 2) + 1 : slashes, L'\\');
        result += ch;
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    result += L'"';
    return result;
}
namespace {
struct CaseInsensitive {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    }
};
Result<std::vector<wchar_t>> environment(const ProcessOptions& options) {
    std::map<std::wstring, std::wstring, CaseInsensitive> values;
    wchar_t* block = GetEnvironmentStringsW();
    if (!block) return error("Cannot read environment");
    for (const wchar_t* p = block; *p; p += std::wcslen(p) + 1) {
        const std::wstring entry(p);
        const auto equals = entry.find(L'=', 1);  // сохраняем также служебные =C:
        if (equals != std::wstring::npos)
            values[entry.substr(0, equals)] = entry.substr(equals + 1);
    }
    FreeEnvironmentStringsW(block);
    for (const auto& [name, value] : options.env) {
        if (name.empty() || name.find('=') != std::string::npos)
            return Error{0, "Invalid environment name"};
        auto key = wide(name);
        auto contents = wide(value);
        if (!key) return key.error();
        if (!contents) return contents.error();
        values[*key] = *contents;
    }
    std::vector<wchar_t> result;
    for (const auto& [name, value] : values) {
        result.insert(result.end(), name.begin(), name.end());
        result.push_back(L'=');
        result.insert(result.end(), value.begin(), value.end());
        result.push_back(0);
    }
    result.push_back(0);
    if (result.size() == 1) result.push_back(0);
    return result;
}
std::optional<std::filesystem::path> resolve_program(const ProcessOptions& options) {
    const auto name = fs::from_utf8(options.argv.front());
    const auto usable = [](std::filesystem::path path) -> std::optional<std::filesystem::path> {
        if (!path.has_extension()) path += L".exe";
        const DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY))
            return std::nullopt;
        return path;
    };
    if (name.has_parent_path()) {
        auto path = name;
        if (path.is_relative() && !options.cwd.empty()) path = options.cwd / path;
        return usable(path);
    }
    std::optional<std::wstring> path;
    for (const auto& [key, value] : options.env) {
        const auto wide_key = wide(key);
        if (wide_key && _wcsicmp(wide_key->c_str(), L"PATH") == 0) {
            const auto override_path = wide(value);
            if (override_path) path = *override_path;
        }
    }
    if (!path) return find_executable(options.argv.front());
    std::wstring_view rest(*path);
    for (;;) {
        const auto semicolon = rest.find(L';');
        auto component = rest.substr(0, semicolon);
        if (component.size() >= 2 && component.front() == L'"' && component.back() == L'"') {
            component.remove_prefix(1);
            component.remove_suffix(1);
        }
        auto dir = std::filesystem::path(component);
        if (dir.is_relative() && !options.cwd.empty()) dir = options.cwd / dir;
        if (auto program = usable(dir / name)) return program;
        if (semicolon == std::wstring_view::npos) break;
        rest.remove_prefix(semicolon + 1);
    }
    return std::nullopt;
}
struct Attributes {
    Attributes() = default;
    Attributes(const Attributes&) = delete;
    Attributes& operator=(const Attributes&) = delete;
    Attributes(Attributes&&) = delete;
    Attributes& operator=(Attributes&&) = delete;
    std::vector<std::max_align_t> bytes;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    ~Attributes() {
        if (list) DeleteProcThreadAttributeList(list);
    }
    bool initialize() {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        bytes.resize((size + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
        auto* candidate = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if (!InitializeProcThreadAttributeList(candidate, 1, 0, &size)) return false;
        list = candidate;
        return true;
    }
};
}  // namespace
Result<Child> spawn(const ProcessOptions& options, HPCON console) {
    if (options.argv.empty() || options.argv.front().empty()) return Error{0, "No program to run"};
    std::wstring command;
    for (const auto& arg : options.argv) {
        auto value = wide(arg);
        if (!value) return value.error();
        if (!command.empty()) command += L' ';
        command += quote_argument(*value);
    }
    if (command.size() >= 32767) return Error{0, "Process command line is too long"};
    const auto executable = resolve_program(options);
    if (!executable)
        return Error{kErrorNotFound, "Program not found in PATH: " + options.argv.front()};
    auto env = environment(options);
    if (!env) return env.error();
    Child child;
    Handle child_input;
    Handle child_output;
    Handle child_errors;
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    Attributes attributes;
    if (!attributes.initialize()) return error("Cannot initialize process attributes");
    startup.lpAttributeList = attributes.list;
    std::array<HANDLE, 3> inherited{};
    if (console) {
        if (!UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                       console, sizeof(console), nullptr, nullptr))
            return error("Cannot attach pseudoconsole");
    } else {
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        const auto pipe = [&](Handle& read, Handle& write) {
            HANDLE r = nullptr;
            HANDLE w = nullptr;
            if (!CreatePipe(&r, &w, &security, 0)) return false;
            read.reset(r);
            write.reset(w);
            return true;
        };
        if (!pipe(child_input, child.input) || !pipe(child.output, child_output) ||
            !pipe(child.errors, child_errors))
            return error("Cannot create process pipes");
        for (auto* const handle : {child.input.get(), child.output.get(), child.errors.get()})
            if (!SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0))
                return error("Cannot protect process pipe");
        inherited = {child_input.get(), child_output.get(), child_errors.get()};
        if (!UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       static_cast<void*>(inherited.data()), sizeof(inherited),
                                       nullptr, nullptr))
            return error("Cannot restrict inherited handles");
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = child_input.get();
        startup.StartupInfo.hStdOutput = child_output.get();
        startup.StartupInfo.hStdError = child_errors.get();
    }
    child.job.reset(CreateJobObjectW(nullptr, nullptr));
    if (!child.job) return error("Cannot create process job");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(child.job.get(), JobObjectExtendedLimitInformation, &limits,
                                 sizeof(limits)))
        return error("Cannot configure process job");
    PROCESS_INFORMATION information{};
    const DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT |
                        CREATE_SUSPENDED | (console ? 0U : CREATE_NO_WINDOW);
    if (!CreateProcessW(executable->c_str(), command.data(), nullptr, nullptr,
                        console ? FALSE : TRUE, flags, env->data(),
                        options.cwd.empty() ? nullptr : options.cwd.c_str(), &startup.StartupInfo,
                        &information))
        return error("Cannot start process");
    child.process.reset(information.hProcess);
    const Handle thread(information.hThread);
    // Ни одной пользовательской инструкции до назначения владельца дерева.
    if (!AssignProcessToJobObject(child.job.get(), child.process.get()) ||
        ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
        const auto failure = error("Cannot own process tree");
        TerminateProcess(child.process.get(), 125);
        WaitForSingleObject(child.process.get(), INFINITE);
        return failure;
    }
    return child;
}
Status write_pipe(HANDLE pipe, std::string_view bytes) {
    while (!bytes.empty()) {
        DWORD written = 0;
        if (!WriteFile(pipe, bytes.data(),
                       static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 65536)), &written,
                       nullptr))
            return error("Cannot write pipe");
        if (!written) return Error{0, "Pipe write made no progress"};
        bytes.remove_prefix(written);
    }
    return {};
}
}  // namespace b3ed::platform::win
