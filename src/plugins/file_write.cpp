// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/file_write.hpp"
#include <atomic>
#include <system_error>
#include <thread>
#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed::plugins {
Result<WriteRequest> parse_write_request(const json::Value& options, bool replace) {
    const auto* object = options.as_object();
    if (!object) return Error{0, "File write expects an options object"};
    json::Object read_options;
    for (const auto& [key, value] : *object) {
        if (key == "path" || key == "base" || key == "timeout_ms") read_options.set(key, value);
        else if (key != "text" && !(replace && key == "expected_text")) return Error{0, "Unknown file write option"};
    }
    const auto path = parse_read_request(read_options);
    if (!path) return path.error();
    if (!path->path.has_filename()) return Error{0, "File write requires a file name"};
    const auto* text = options.find("text");
    const auto* expected = options.find("expected_text");
    if (!text || !text->as_string() || !utf8::is_valid(*text->as_string()) || text->as_string()->size() > kMaxReadBytes)
        return Error{0, "text must be a UTF-8 string up to 1 MiB"};
    if (replace && (!expected || !expected->as_string() || !utf8::is_valid(*expected->as_string()) ||
        expected->as_string()->size() > kMaxReadBytes - text->as_string()->size()))
        return Error{0, "Replacement requires UTF-8 expected_text; combined text limit is 1 MiB"};
    WriteRequest request;
    request.path = path->path; request.timeout = path->timeout; request.text = *text->as_string();
    if (replace) request.expected_text = *expected->as_string();
    return request;
}
json::Value write_operation_value(const WriteRequest& request) {
    json::Object options;
    options.set("path", fs::to_utf8(request.path)); options.set("text", request.text);
    options.set("timeout_ms", static_cast<std::int64_t>(request.timeout.count()));
    if (request.expected_text) options.set("expected_text", *request.expected_text);
    json::Object value; value.set("replace", request.expected_text.has_value()); value.set("options", std::move(options));
    return value;
}
Result<WriteRequest> parse_write_operation(const json::Value& value) {
    const auto* replace = value.find("replace");
    const auto* options = value.find("options");
    const auto replacing = replace ? replace->as_bool() : std::nullopt;
    if (!value.as_object() || value.as_object()->size() != 2 || !replacing || !options)
        return Error{0, "Invalid file write operation"};
    return parse_write_request(*options, *replacing);
}
json::Value write_error(std::string code, std::string message, std::string publication, int system_code) {
    if (!utf8::is_valid(message) || message.size() > 32768) message = "File write failed";
    auto value = read_error(std::move(code), std::move(message), system_code);
    value.as_object()->set("publication", std::move(publication)); return value;
}
bool valid_write_result(const json::Value& value) {
    const auto* ok = value.find("ok");
    const auto* publication = value.find("publication");
    const auto success = ok ? ok->as_bool() : std::nullopt;
    if (!value.as_object() || !success || !publication || !publication->as_string()) return false;
    const auto& state = *publication->as_string();
    if (*success) return value.as_object()->size() == 2 && state == "complete";
    if (state != "none" && state != "complete" && state != "unknown") return false;
    auto error = value; error.as_object()->erase("publication");
    return valid_read_result(error, 0);
}
namespace {
std::atomic<std::size_t>& live_writes() { static std::atomic<std::size_t> count{0}; return count; }
struct WriteSlot {
    WriteSlot() = default;
    WriteSlot(const WriteSlot&) = delete;
    WriteSlot& operator=(const WriteSlot&) = delete;
    WriteSlot(WriteSlot&&) = delete;
    WriteSlot& operator=(WriteSlot&&) = delete;
    ~WriteSlot() { --live_writes(); }
};
}
struct FileWrite::State {
    std::atomic<bool> cancelled{false};
    std::atomic<bool> done{false};
    std::mutex mutex;
    json::Value result;
};
FileWrite::FileWrite(std::shared_ptr<State> state, Clock::time_point deadline) : state_(std::move(state)), deadline_(deadline) {}
FileWrite::~FileWrite() { state_->cancelled = true; }
Result<std::shared_ptr<FileWrite>> FileWrite::start(const WriteRequest& request, std::function<void()> wake,
    std::function<bool()> cancelled) {
    const auto checked = parse_write_operation(write_operation_value(request));
    if (!checked) return checked.error();
    if (live_writes().fetch_add(1) >= kLimit) {
        --live_writes(); return Error{0, "Background file write capacity is exhausted"};
    }
    const auto slot = std::make_shared<WriteSlot>();
    auto state = std::make_shared<State>();
    const auto deadline = Clock::now() + request.timeout;
    try {
        // Работник владеет временным файлом до его уборки; отмена не join-ит поток.
        // Даже застрявший системный вызов удерживает слот, поэтому их не больше 32.
        std::thread([state, slot, request, deadline, wake = std::move(wake), cancelled = std::move(cancelled)] {
            const auto outcome = fs::write_file_checked(request.path, request.text, request.expected_text, [&] {
                const bool invalid = cancelled && cancelled();
                return state->cancelled || Clock::now() >= deadline || invalid;
            });
            json::Value result;
            if (outcome.error) {
                std::string code = "io";
                if (outcome.error->code == fs::kErrorExists) code = "exists";
                else if (outcome.error->code == fs::kErrorConflict) code = "conflict";
                else if (outcome.error->code == fs::kErrorWriteCancelled) code = Clock::now() >= deadline ? "timeout" : "cancelled";
                std::string publication = outcome.published ? "complete" : "none";
                if (outcome.error->code == fs::kErrorPublicationUnknown) publication = "unknown";
                result = write_error(std::move(code), outcome.error->message, std::move(publication), outcome.error->code);
            } else {
                json::Object value; value.set("ok", true); value.set("publication", "complete"); result = std::move(value);
            }
            {
                const std::scoped_lock lock(state->mutex); state->result = std::move(result); state->done = true;
            }
            if (wake) wake();
        }).detach();
    } catch (const std::system_error& error) {
        return Error{error.code().value(), "Cannot start file writer"};
    }
    return std::shared_ptr<FileWrite>(new FileWrite(std::move(state), deadline));
}
bool FileWrite::ready() const { return state_->done || Clock::now() >= deadline_; }
json::Value FileWrite::take() {
    if (!state_->done) {
        if (Clock::now() >= deadline_) {
            state_->cancelled = true;
            return write_error("timeout", "File write timed out; inspect the file before retrying", "unknown");
        }
        return write_error("worker_failed", "File write is not complete", "unknown");
    }
    const std::scoped_lock lock(state_->mutex); return state_->result;
}
}  // namespace b3ed::plugins
