// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/process_io.hpp"
#include <algorithm>
#include <atomic>
#include <limits>
#include <set>
#include <system_error>
#include <thread>
#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed::plugins {
namespace {
bool argument(const json::Value& value, bool empty, std::size_t limit = 8192, bool nul = false) {
    const auto* text = value.as_string();
    return text && (empty || !text->empty()) && text->size() <= limit && utf8::is_valid(*text) &&
        (nul || text->find('\0') == std::string::npos);
}
bool env_name(std::string_view name) {
    if (name.empty() || name.size() > 256) return false;
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    return letter(name.front()) && std::ranges::all_of(name, [&](char c) { return letter(c) || (c >= '0' && c <= '9'); });
}
std::string env_key(std::string name) {
    for (auto& c : name) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return name;
}
}
Result<ProcessRequest> parse_process_request(const json::Value& options) {
    const auto* object = options.as_object();
    if (!object) return Error{0, "run_process expects an options object"};
    for (const auto& [key, value] : *object) {
        (void)value;
        if (key != "argv" && key != "cwd" && key != "env" && key != "stdin" && key != "max_output_bytes" && key != "timeout_ms")
            return Error{0, "Unknown run_process option"};
    }
    const auto* argv = options.find("argv");
    const auto* cwd = options.find("cwd");
    if (!argv || !argv->as_array() || argv->as_array()->empty() || argv->as_array()->size() > 256)
        return Error{0, "argv must be an array with 1 to 256 strings"};
    if (!cwd || !argument(*cwd, false) || !fs::from_utf8(*cwd->as_string()).is_absolute())
        return Error{0, "cwd must be an explicit absolute UTF-8 path without NUL"};
    ProcessRequest request; request.process.cwd = fs::from_utf8(*cwd->as_string());
    std::size_t bytes = cwd->as_string()->size();
    for (const auto& value : *argv->as_array()) {
        if (!argument(value, !request.process.argv.empty())) return Error{0, "Invalid argv string (UTF-8, no NUL, at most 8192 bytes)"};
        request.process.argv.push_back(*value.as_string()); bytes += value.as_string()->size();
    }
    if (const auto* input = options.find("stdin")) {
        if (!argument(*input, true, kMaxReadBytes, true)) return Error{0, "stdin must be UTF-8, up to 1 MiB; NUL is allowed"};
        request.input = *input->as_string(); bytes += request.input.size();
    }
    if (const auto* env = options.find("env")) {
        if (!env->as_object() || env->as_object()->size() > 128) return Error{0, "env must be an object with at most 128 entries"};
        std::set<std::string> names;
        for (const auto& [name, value] : *env->as_object()) {
            if (!env_name(name) || !argument(value, true) || !names.insert(env_key(name)).second)
                return Error{0, "Invalid or duplicate env name/value (names are compared without case)"};
            request.process.env.emplace_back(name, *value.as_string()); bytes += name.size() + value.as_string()->size();
        }
    }
    if (bytes > kMaxReadBytes) return Error{0, "Process string data exceeded 1 MiB"};
    if (const auto* limit = options.find("max_output_bytes")) {
        const auto value = limit->is_integer() ? limit->as_integer() : std::nullopt;
        if (!value || *value < 0 || std::cmp_greater(*value, kMaxReadBytes)) return Error{0, "max_output_bytes must be 0 to 1048576"};
        request.max_output_bytes = static_cast<std::size_t>(*value);
    }
    if (const auto* timeout = options.find("timeout_ms")) {
        const auto value = timeout->is_integer() ? timeout->as_integer() : std::nullopt;
        if (!value || *value < 1 || *value > 30000) return Error{0, "timeout_ms must be 1 to 30000"};
        request.timeout = std::chrono::milliseconds{*value};
    }
    return request;
}
json::Value process_request_value(const ProcessRequest& request) {
    json::Object value; json::Array argv; json::Object env;
    for (const auto& arg : request.process.argv) argv.emplace_back(arg);
    for (const auto& [name, text] : request.process.env) env.set(name, text);
    value.set("argv", std::move(argv)); value.set("cwd", fs::to_utf8(request.process.cwd));
    value.set("env", std::move(env)); value.set("stdin", request.input);
    value.set("max_output_bytes", static_cast<std::int64_t>(request.max_output_bytes));
    value.set("timeout_ms", static_cast<std::int64_t>(request.timeout.count())); return value;
}
json::Value process_error(std::string code, std::string message, int system_code) {
    if (!utf8::is_valid(message) || message.size() > 32768) message = "Process operation failed";
    return read_error(std::move(code), std::move(message), system_code);
}
bool valid_process_result(const json::Value& value, std::size_t limit) {
    const auto* ok = value.find("ok");
    const auto success = ok ? ok->as_bool() : std::nullopt;
    if (!success) return false;
    if (!*success) return valid_read_result(value, 0);
    const auto* out = value.find("stdout");
    const auto* err = value.find("stderr");
    const auto* exit = value.find("exit_code");
    const auto code = exit && exit->is_integer() ? exit->as_integer() : std::nullopt;
    return value.as_object() && value.as_object()->size() == 4 && code &&
        *code >= std::numeric_limits<int>::min() && *code <= std::numeric_limits<int>::max() &&
        out && out->as_string() && err && err->as_string() && out->as_string()->size() <= limit &&
        err->as_string()->size() <= limit - out->as_string()->size() &&
        utf8::is_valid(*out->as_string()) && utf8::is_valid(*err->as_string());
}
namespace {
std::atomic<std::size_t>& live_tasks() { static std::atomic<std::size_t> count{0}; return count; }
struct ProcessSlot {
    ProcessSlot() = default;
    ProcessSlot(const ProcessSlot&) = delete;
    ProcessSlot& operator=(const ProcessSlot&) = delete;
    ProcessSlot(ProcessSlot&&) = delete;
    ProcessSlot& operator=(ProcessSlot&&) = delete;
    ~ProcessSlot() { --live_tasks(); }
};
json::Value process_result(const Result<platform::ProcessOutput>& result) {
    if (!result) {
        const auto& error = result.error();
        std::string code = "io";
        if (error.code == platform::kErrorCancelled) code = "cancelled";
        else if (error.code == platform::kErrorProcessTimeout) code = "timeout";
        else if (error.code == platform::kErrorProcessOutputLimit) code = "too_large";
        else if (error.code == platform::kErrorNotFound) code = "not_found";
        return process_error(std::move(code), error.message, error.code);
    }
    if (!utf8::is_valid(result->out) || !utf8::is_valid(result->err)) return process_error("invalid_utf8", "Process output is not valid UTF-8");
    json::Object value; value.set("ok", true); value.set("exit_code", result->exit_code);
    value.set("stdout", result->out); value.set("stderr", result->err); return value;
}
}
struct TaskProcess::State {
    std::shared_ptr<platform::ProcessControl> control = std::make_shared<platform::ProcessControl>();
    std::atomic<bool> done{false};
    std::mutex mutex;
    json::Value result;
};
TaskProcess::TaskProcess(std::shared_ptr<State> state, Clock::time_point deadline) : state_(std::move(state)), deadline_(deadline) {}
TaskProcess::~TaskProcess() { state_->control->cancel(); }
Result<std::shared_ptr<TaskProcess>> TaskProcess::start(const ProcessRequest& request, std::function<void()> wake,
    std::function<bool()> cancelled) {
    auto checked = parse_process_request(process_request_value(request));
    if (!checked) return checked.error();
    if (live_tasks().fetch_add(1) >= kLimit) { --live_tasks(); return Error{0, "Background process operation capacity is exhausted"}; }
    const auto slot = std::make_shared<ProcessSlot>();
    auto state = std::make_shared<State>();
    const auto deadline = Clock::now() + checked->timeout;
    try {
        // Ни Service, ни UI не join-ят работника. Квота удерживается до завершения
        // native wait и закрытия каналов, в том числе после отмены владельца.
        std::thread([state, slot, request = std::move(*checked), deadline, wake = std::move(wake), cancelled = std::move(cancelled)] {
            const auto result = platform::run_owned_process(request.process, request.input, deadline, request.max_output_bytes, [&] {
                const bool invalid = cancelled && cancelled(); return state->control->cancelled() || invalid;
            }, state->control);
            auto response = process_result(result);
            {
                const std::scoped_lock lock(state->mutex); state->result = std::move(response); state->done = true;
            }
            if (wake) wake();
        }).detach();
    } catch (const std::system_error& error) {
        return Error{error.code().value(), "Cannot start process operation worker"};
    }
    return std::shared_ptr<TaskProcess>(new TaskProcess(std::move(state), deadline));
}
bool TaskProcess::ready() const { return state_->done || Clock::now() >= deadline_; }
json::Value TaskProcess::take() {
    if (!state_->done) {
        if (Clock::now() >= deadline_) { state_->control->cancel(); return process_error("timeout", "Process operation timed out; cleanup continues in background"); }
        return process_error("worker_failed", "Process operation is not complete");
    }
    const std::scoped_lock lock(state_->mutex); return state_->result;
}
}  // namespace b3ed::plugins
