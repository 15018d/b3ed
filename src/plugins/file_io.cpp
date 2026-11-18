// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/file_io.hpp"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <iostream>
#include "core/utf8.hpp"
#include "platform/fs.hpp"
#include "plugins/manifest.hpp"

namespace b3ed::plugins {
namespace {
bool path_string(const json::Value* value) {
    return value && value->as_string() && !value->as_string()->empty() &&
        value->as_string()->size() <= 8192 && value->as_string()->find('\0') == std::string::npos &&
        utf8::is_valid(*value->as_string());
}
}
Result<ReadRequest> parse_read_request(const json::Value& options) {
    const auto* object = options.as_object();
    if (!object) return Error{0, "read_text_file expects an options object"};
    for (const auto& [key, value] : *object) {
        (void)value;
        if (key != "path" && key != "base" && key != "max_bytes" && key != "timeout_ms")
            return Error{0, "Unknown read_text_file option"};
    }
    const auto* path = options.find("path");
    if (!path_string(path)) return Error{0, "Expected a nonempty UTF-8 path without NUL (at most 8192 bytes)"};
    ReadRequest result;
    result.path = fs::from_utf8(*path->as_string());
    const auto* base = options.find("base");
    if (base && (!path_string(base) || !fs::from_utf8(*base->as_string()).is_absolute()))
        return Error{0, "The read_text_file base must be an absolute path"};
    if (!result.path.is_absolute()) {
        if (!base) return Error{0, "Relative paths require an explicit absolute base"};
        result.path = fs::from_utf8(*base->as_string()) / result.path;
    }
    if (!result.path.is_absolute() || fs::to_utf8(result.path).size() > 8192)
        return Error{0, "Resolved read_text_file path is invalid or too long"};
    if (const auto* size = options.find("max_bytes")) {
        const auto value = size->is_integer() ? size->as_integer() : std::nullopt;
        if (!value || *value < 0 || std::cmp_greater(*value, kMaxReadBytes))
            return Error{0, "max_bytes must be an integer from 0 to 1048576"};
        result.max_bytes = static_cast<std::size_t>(*value);
    }
    if (const auto* timeout = options.find("timeout_ms")) {
        const auto value = timeout->is_integer() ? timeout->as_integer() : std::nullopt;
        if (!value || *value < 1 || *value > 30000) return Error{0, "timeout_ms must be an integer from 1 to 30000"};
        result.timeout = std::chrono::milliseconds{*value};
    }
    return result;
}
json::Value read_request_value(const ReadRequest& request) {
    json::Object value;
    value.set("path", fs::to_utf8(request.path));
    value.set("max_bytes", static_cast<std::int64_t>(request.max_bytes));
    value.set("timeout_ms", static_cast<std::int64_t>(request.timeout.count()));
    return value;
}
json::Value read_error(std::string code, std::string message, int system_code) {
    if (!utf8::is_valid(message) || message.size() > 32768) message = "File read failed";
    json::Object error; error.set("code", std::move(code)); error.set("message", std::move(message)); error.set("system_code", system_code);
    json::Object result; result.set("ok", false); result.set("error", std::move(error)); return result;
}
bool valid_read_result(const json::Value& value, std::size_t limit) {
    if (!value.as_object() || value.as_object()->size() != 2) return false;
    const auto* ok = value.find("ok");
    const auto success = ok ? ok->as_bool() : std::nullopt;
    if (!success) return false;
    if (*success) {
        const auto* text = value.find("text");
        return text && text->as_string() && text->as_string()->size() <= limit && utf8::is_valid(*text->as_string());
    }
    const auto* error = value.find("error");
    const auto* code = error ? error->find("code") : nullptr;
    const auto* message = error ? error->find("message") : nullptr;
    const auto* system = error ? error->find("system_code") : nullptr;
    return error && error->as_object() && error->as_object()->size() == 3 &&
        code && code->as_string() && !code->as_string()->empty() && code->as_string()->size() <= 80 && utf8::is_valid(*code->as_string()) &&
        message && message->as_string() && message->as_string()->size() <= 32768 && utf8::is_valid(*message->as_string()) &&
        system && system->is_integer();
}
json::Value read_text_file(const ReadRequest& request) {
    const auto text = fs::read_file_bounded(request.path, request.max_bytes);
    if (!text) {
        std::string code = "io";
        if (text.error().code == fs::kErrorTooLarge) code = "too_large";
        else if (text.error().code == fs::kErrorNotRegular) code = "not_regular";
        return read_error(std::move(code), text.error().message, text.error().code);
    }
    if (!utf8::is_valid(*text)) return read_error("invalid_utf8", "File is not valid UTF-8");
    json::Object result; result.set("ok", true); result.set("text", *text); return result;
}
int run_file_reader(std::string_view path, std::string_view limit) {
    std::size_t size = 0;
    const auto [end, error] = std::from_chars(limit.data(), limit.data() + limit.size(), size);
    if (error != std::errc{} || end != limit.data() + limit.size() || size > kMaxReadBytes) return 2;
    json::Object options; options.set("path", std::string(path)); options.set("max_bytes", static_cast<std::int64_t>(size));
    const auto request = parse_read_request(options);
    if (!request) return 2;
    std::cout << json::write(read_text_file(*request), {.indent = 0}) << '\n' << std::flush;
    return std::cout ? 0 : 2;
}
void ReadWake::notify() { const std::scoped_lock lock(mutex_); if (notify_) notify_(); }
void ReadWake::close() { const std::scoped_lock lock(mutex_); notify_ = {}; }

struct FileRead::State {
    std::mutex mutex;
    std::string bytes;
    std::atomic<bool> done{false};
    bool overflow = false;
    int exit_code = 0;
    Clock::time_point completed;
    std::string stderr_text;
};
FileRead::FileRead(std::shared_ptr<State> state, std::unique_ptr<platform::BackgroundProcess> process,
                   ReadRequest request, Clock::time_point deadline)
    : state_(std::move(state)), process_(std::move(process)), request_(std::move(request)), deadline_(deadline) {}
Result<std::shared_ptr<FileRead>> FileRead::start(const std::filesystem::path& executable,
    const ReadRequest& request, const std::function<void()>& wake) {
    const auto checked = parse_read_request(read_request_value(request));
    if (!checked) return checked.error();
    auto state = std::make_shared<State>();
    const auto deadline = Clock::now() + request.timeout;
    const auto wire_limit = (6 * std::max(request.max_bytes, std::size_t{32768})) + 4096;
    auto process = platform::BackgroundProcess::start(
        {.argv = {fs::to_utf8(executable), "--plugin-read-text", fs::to_utf8(request.path), std::to_string(request.max_bytes)}},
        [state, wake, wire_limit](std::string_view bytes) {
            bool signal = false;
            {
                const std::scoped_lock lock(state->mutex);
                if (state->done) return;
                if (bytes.size() > wire_limit - state->bytes.size()) {
                    state->overflow = true; state->completed = Clock::now(); state->done = true; signal = true;
                } else { state->bytes += bytes; }
            }
            if (signal && wake) wake();
        }, [state](std::string_view bytes) {
            const std::scoped_lock lock(state->mutex);
            if (state->stderr_text.size() < 16000) state->stderr_text.append(bytes.substr(0, 16000 - state->stderr_text.size()));
        }, [state, wake](int code) {
            {
                const std::scoped_lock lock(state->mutex);
                state->exit_code = code; state->completed = Clock::now(); state->done = true;
            }
            if (wake) wake();
        });
    if (!process) return process.error();
    return std::shared_ptr<FileRead>(new FileRead(std::move(state), std::move(*process), request, deadline));
}
bool FileRead::ready() const {
    // Планировщик держит свой мьютекс: готовность не должна ждать копирования I/O-буфера.
    return state_->done || Clock::now() >= deadline_;
}
json::Value FileRead::take() {
    std::string bytes;
    {
        const std::scoped_lock lock(state_->mutex);
        if ((state_->done && state_->completed >= deadline_) || (!state_->done && Clock::now() >= deadline_))
            return read_error("timeout", "File read timed out");
        if (!state_->done) return read_error("worker_failed", "File read is not complete");
        if (state_->overflow || state_->exit_code != 0)
            return read_error("worker_failed", "File reader stopped or exceeded its output limit: " + state_->stderr_text);
        bytes = std::move(state_->bytes);
    }
    auto parsed = json::parse(bytes, {.max_depth = 8});
    if (!parsed || !valid_read_result(*parsed, request_.max_bytes)) return read_error("worker_failed", "Invalid file reader response");
    return std::move(*parsed);
}
}  // namespace b3ed::plugins
