// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/http_io.hpp"
#include <algorithm>
#include <atomic>
#include <iostream>
#include <thread>
#include <system_error>
#include "core/utf8.hpp"
#include "platform/fs.hpp"

namespace b3ed::plugins {
namespace {
constexpr std::size_t kRequestBody = 262144;
constexpr std::size_t kRequestHeaders = 32768;
constexpr std::size_t kRequestWire = std::size_t{2} * 1024 * 1024;
std::string lower(std::string text) {
    for (auto& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}
bool url_ok(std::string_view url) {
    if (url.empty() || url.size() > 8192 || url.find('#') != std::string_view::npos ||
        !std::ranges::all_of(url, [](unsigned char c) { return c > 32 && c < 127; })) return false;
    std::size_t prefix = 0;
    if (url.starts_with("http://")) prefix = 7;
    else if (url.starts_with("https://")) prefix = 8;
    else return false;
    const auto authority = url.substr(prefix, url.find_first_of("/?", prefix) - prefix);
    return !authority.empty() && authority.find('@') == std::string_view::npos && authority.find('\\') == std::string_view::npos &&
        platform::http_url_valid(url);
}
bool headers_ok(const json::Value& input, std::vector<platform::HttpHeader>& output, bool request) {
    const auto* array = input.as_array();
    if (!array || array->size() > (request ? 64U : platform::kHttpHeaderCount)) return false;
    std::size_t bytes = 0;
    for (const auto& entry : *array) {
        const auto* name = entry.find("name"); const auto* value = entry.find("value");
        if (!entry.as_object() || entry.as_object()->size() != 2 || !name || !name->as_string() || !value || !value->as_string() ||
            !platform::http_header_name(*name->as_string()) || !platform::http_header_value(*value->as_string())) return false;
        if (request) {
            const auto normalized = lower(*name->as_string());
            if (normalized == "host" || normalized == "content-length" || normalized == "transfer-encoding" ||
                normalized == "connection" || normalized == "proxy-connection" || normalized == "expect") return false;
        }
        bytes += name->as_string()->size() + value->as_string()->size() + 4;
        if (bytes > (request ? kRequestHeaders : platform::kHttpHeaderLimit)) return false;
        output.push_back({*name->as_string(), *value->as_string()});
    }
    return true;
}
json::Value header_values(const std::vector<platform::HttpHeader>& headers) {
    json::Array values;
    for (const auto& header : headers) { json::Object value; value.set("name", header.name); value.set("value", header.value); values.emplace_back(std::move(value)); }
    return values;
}
}
Result<platform::HttpRequest> parse_http_request(const json::Value& options) {
    if (!options.as_object()) return Error{0, "http_request expects an options object"};
    for (const auto& [key, value] : *options.as_object()) {
        (void)value;
        if (key != "url" && key != "method" && key != "headers" && key != "body" && key != "max_response_bytes" && key != "timeout_ms")
            return Error{0, "Unknown http_request option"};
    }
    const auto* url = options.find("url");
    if (!url || !url->as_string() || !url_ok(*url->as_string()))
        return Error{0, "url must be an absolute ASCII http(s) URL, up to 8192 bytes, without credentials, fragment or whitespace"};
    platform::HttpRequest request; request.url = *url->as_string();
    if (const auto* method = options.find("method")) {
        if (!method->as_string()) return Error{0, "method must be a string"};
        request.method = *method->as_string();
        const std::string_view allowed[] = {"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"};
        if (std::ranges::find(allowed, request.method) == std::end(allowed)) return Error{0, "Unsupported HTTP method"};
    }
    if (const auto* headers = options.find("headers"); headers && !headers_ok(*headers, request.headers, true))
        return Error{0, "Invalid HTTP headers (64 fields, 32 KiB, no control characters or transport-managed fields)"};
    if (const auto* body = options.find("body")) {
        if (!body->as_string() || body->as_string()->size() > kRequestBody || !utf8::is_valid(*body->as_string()))
            return Error{0, "body must be UTF-8 up to 256 KiB"};
        request.body = *body->as_string();
        if (!request.body.empty() && (request.method == "GET" || request.method == "HEAD")) return Error{0, "GET and HEAD do not accept a body"};
    }
    if (const auto* limit = options.find("max_response_bytes")) {
        const auto value = limit->is_integer() ? limit->as_integer() : std::nullopt;
        if (!value || *value < 0 || std::cmp_greater(*value, platform::kHttpBodyLimit)) return Error{0, "max_response_bytes must be 0 to 524288"};
        request.max_response_bytes = static_cast<std::size_t>(*value);
    }
    if (const auto* timeout = options.find("timeout_ms")) {
        const auto value = timeout->is_integer() ? timeout->as_integer() : std::nullopt;
        if (!value || *value < 1 || *value > 30000) return Error{0, "timeout_ms must be 1 to 30000"};
        request.timeout = std::chrono::milliseconds{*value};
    }
    return request;
}
json::Value http_request_value(const platform::HttpRequest& request) {
    json::Object value; value.set("url", request.url); value.set("method", request.method);
    value.set("body", request.body); value.set("headers", header_values(request.headers));
    value.set("timeout_ms", static_cast<std::int64_t>(request.timeout.count()));
    value.set("max_response_bytes", static_cast<std::int64_t>(request.max_response_bytes)); return value;
}
bool valid_http_result(const json::Value& value, std::size_t limit) {
    const auto* ok = value.find("ok"); const auto success = ok ? ok->as_bool() : std::nullopt;
    if (!success) return false;
    if (!*success) return valid_read_result(value, 0);
    const auto* status = value.find("status"); const auto code = status && status->is_integer() ? status->as_integer() : std::nullopt;
    const auto* body = value.find("body"); const auto* headers = value.find("headers");
    std::vector<platform::HttpHeader> checked;
    return value.as_object() && value.as_object()->size() == 4 && code && *code >= 100 && *code <= 599 &&
        body && body->as_string() && body->as_string()->size() <= limit && utf8::is_valid(*body->as_string()) &&
        headers && headers_ok(*headers, checked, false);
}
int run_http_helper() {
    std::string bytes; char character = 0;
    while (std::cin.get(character) && character != '\n') {
        if (bytes.size() >= kRequestWire) return 2;
        bytes += character;
    }
    const auto input = json::parse(bytes, {.max_depth = 8});
    if (!input) return 2;
    const auto request = parse_http_request(*input);
    if (!request) return 2;
    const auto response = platform::http_request(*request);
    json::Value result;
    if (!response) { result = read_error(response.error().code, response.error().message, response.error().system_code); }
    else {
        json::Object value; value.set("ok", true); value.set("status", response->status); value.set("body", response->body);
        value.set("headers", header_values(response->headers)); result = std::move(value);
    }
    std::cout << json::write(result, {.indent = 0}) << '\n'; return 0;
}
namespace {
std::atomic<std::size_t>& live_http() { static std::atomic<std::size_t> count{0}; return count; }
struct HttpSlot {
    HttpSlot() = default;
    HttpSlot(const HttpSlot&) = delete;
    HttpSlot& operator=(const HttpSlot&) = delete;
    HttpSlot(HttpSlot&&) = delete;
    HttpSlot& operator=(HttpSlot&&) = delete;
    ~HttpSlot() { --live_http(); }
};
json::Value helper_result(const Result<platform::ProcessOutput>& result, std::size_t limit) {
    if (!result) {
        if (result.error().code == platform::kErrorProcessTimeout) return read_error("timeout", "HTTP request timed out; server effects may have occurred");
        if (result.error().code == platform::kErrorCancelled) return read_error("cancelled", "HTTP request cancelled");
        return read_error("worker_failed", "HTTP helper failed", result.error().code);
    }
    if (result->exit_code != 0) return read_error("worker_failed", "HTTP helper stopped unexpectedly");
    auto parsed = json::parse(result->out, {.max_depth = 8});
    if (!parsed || !valid_http_result(*parsed, limit)) return read_error("worker_failed", "Invalid HTTP helper response");
    return std::move(*parsed);
}
}
struct TaskHttp::State {
    std::shared_ptr<platform::ProcessControl> control = std::make_shared<platform::ProcessControl>();
    std::atomic<bool> done{false};
    std::mutex mutex;
    Clock::time_point completed;
    json::Value result;
};
TaskHttp::TaskHttp(std::shared_ptr<State> state, Clock::time_point deadline) : state_(std::move(state)), deadline_(deadline) {}
TaskHttp::~TaskHttp() { state_->control->cancel(); }
Result<std::shared_ptr<TaskHttp>> TaskHttp::start(const platform::HttpRequest& request, const std::filesystem::path& executable,
    std::function<void()> wake, std::function<bool()> cancelled) {
    const auto checked = parse_http_request(http_request_value(request)); if (!checked) return checked.error();
    const auto deadline = Clock::now() + checked->timeout;
    if (live_http().fetch_add(1) >= kLimit) { --live_http(); return Error{0, "HTTP operation capacity is exhausted"}; }
    const auto slot = std::make_shared<HttpSlot>();
    auto state = std::make_shared<State>();
    const auto input = json::write(http_request_value(*checked), {.indent = 0}) + '\n';
    try {
        std::thread([state, slot, input, executable, limit = checked->max_response_bytes, deadline,
                     wake = std::move(wake), cancelled = std::move(cancelled)] {
            const auto result = platform::run_owned_process({.argv = {fs::to_utf8(executable), "--plugin-http"}}, input, deadline,
                (6 * (limit + platform::kHttpHeaderLimit)) + 65536, [&] {
                    const bool invalid = cancelled && cancelled(); return state->control->cancelled() || invalid;
                }, state->control);
            auto response = helper_result(result, limit);
            {
                const std::scoped_lock lock(state->mutex); state->result = std::move(response); state->completed = Clock::now(); state->done = true;
            }
            if (wake) wake();
        }).detach();
    } catch (const std::system_error& error) { return Error{error.code().value(), "Cannot start HTTP worker"}; }
    return std::shared_ptr<TaskHttp>(new TaskHttp(std::move(state), deadline));
}
bool TaskHttp::ready() const { return state_->done || Clock::now() >= deadline_; }
json::Value TaskHttp::take() {
    const std::scoped_lock lock(state_->mutex);
    if ((!state_->done && Clock::now() >= deadline_) || (state_->done && state_->completed >= deadline_)) {
        state_->control->cancel(); return read_error("timeout", "HTTP request timed out; server effects may have occurred");
    }
    if (!state_->done) return read_error("worker_failed", "HTTP request is not complete");
    return state_->result;
}
}  // namespace b3ed::plugins
