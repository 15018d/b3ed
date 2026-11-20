// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Транспорт libcurl только в помощнике: отмена убирает и зависший resolver.
// URL-парсер используется и при проверке options, без сетевого I/O и TLS init.
#include "platform/http.hpp"
#include <curl/curl.h>
#include <algorithm>
#include <memory>
#include "core/utf8.hpp"

namespace b3ed::platform {
bool http_header_name(std::string_view name) {
    return !name.empty() && name.size() <= 128 && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            std::string_view("!#$%&'*+-.^_`|~").find(c) != std::string_view::npos;
    });
}
bool http_header_value(std::string_view value) {
    return utf8::is_valid(value) && std::ranges::all_of(value, [](unsigned char c) { return c == '\t' || (c >= 32 && c != 127); });
}
bool http_url_valid(std::string_view url) {
    const std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> parsed(curl_url(), curl_url_cleanup);
    if (!parsed) return false;
    const std::string text(url);
    return curl_url_set(parsed.get(), CURLUPART_URL, text.c_str(), CURLU_DISALLOW_USER) == CURLUE_OK;
}
namespace {
struct Transfer {
    HttpResponse response;
    std::size_t limit = 0;
    std::size_t header_bytes = 0;
    std::size_t header_count = 0;
    bool too_large = false;
    bool bad_header = false;
};
// NOLINTNEXTLINE(misc-const-correctness): сигнатура curl_write_callback требует char*.
std::size_t body_received(char* data, std::size_t size, std::size_t count, void* user) {
    auto& transfer = *static_cast<Transfer*>(user);
    const auto bytes = size * count;
    if (bytes > transfer.limit - transfer.response.body.size()) { transfer.too_large = true; return 0; }
    transfer.response.body.append(data, bytes); return bytes;
}
// NOLINTNEXTLINE(misc-const-correctness): сигнатура curl_write_callback требует char*.
std::size_t header_received(char* data, std::size_t size, std::size_t count, void* user) {
    auto& transfer = *static_cast<Transfer*>(user);
    const auto bytes = size * count;
    if (bytes > kHttpHeaderLimit - transfer.header_bytes) { transfer.too_large = true; return 0; }
    transfer.header_bytes += bytes;
    std::string_view line(data, bytes);
    if (line.starts_with("HTTP/")) { transfer.response.headers.clear(); return bytes; }
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
    if (line.empty()) return bytes;
    if (++transfer.header_count > kHttpHeaderCount) { transfer.too_large = true; return 0; }
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) { transfer.bad_header = true; return 0; }
    const auto name = line.substr(0, colon);
    auto value = line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
    if (!http_header_name(name) || !http_header_value(value)) { transfer.bad_header = true; return 0; }
    transfer.response.headers.push_back({std::string(name), std::string(value)}); return bytes;
}
std::string_view error_code(CURLcode code) {
    switch (code) {
        case CURLE_OPERATION_TIMEDOUT: return "timeout";
        case CURLE_COULDNT_RESOLVE_HOST: return "dns";
        case CURLE_COULDNT_CONNECT: return "connect";
        case CURLE_TOO_LARGE: case CURLE_FILESIZE_EXCEEDED: return "too_large";
        case CURLE_WEIRD_SERVER_REPLY: return "protocol";
        case CURLE_PEER_FAILED_VERIFICATION: case CURLE_SSL_CONNECT_ERROR: case CURLE_SSL_CACERT_BADFILE: return "tls";
        default: return "io";
    }
}
}
Result<HttpResponse, HttpError> http_request(const HttpRequest& request) {
    const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) return HttpError{"worker_failed", "Cannot initialize HTTP transport", initialized};
    // Помощник исполняет один запрос; cleanup выполняется до выхода и публикации ответа.
    struct Cleanup {
        Cleanup() = default;
        Cleanup(const Cleanup&) = delete;
        Cleanup& operator=(const Cleanup&) = delete;
        Cleanup(Cleanup&&) = delete;
        Cleanup& operator=(Cleanup&&) = delete;
        ~Cleanup() { curl_global_cleanup(); }
    };
    const Cleanup cleanup;
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(), curl_easy_cleanup);
    if (!handle) return HttpError{"worker_failed", "Cannot allocate HTTP transport", 0};
    Transfer transfer; transfer.limit = request.max_response_bytes;
    CURLcode configured = CURLE_OK;
    const auto set = [&]<typename T>(CURLoption option, T value) {
        if (configured == CURLE_OK) configured = curl_easy_setopt(handle.get(), option, value);
    };
    set(CURLOPT_URL, request.url.c_str());
    set(CURLOPT_PROTOCOLS_STR, "http,https");
    set(CURLOPT_DISALLOW_USERNAME_IN_URL, 1L);
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_TIMEOUT_MS, static_cast<long>(request.timeout.count()));
    set(CURLOPT_SSL_VERIFYPEER, 1L); set(CURLOPT_SSL_VERIFYHOST, 2L);
    set(CURLOPT_HTTP_CONTENT_DECODING, 0L);
    set(CURLOPT_WRITEFUNCTION, body_received); set(CURLOPT_WRITEDATA, &transfer);
    set(CURLOPT_HEADERFUNCTION, header_received); set(CURLOPT_HEADERDATA, &transfer);
    if (request.method == "HEAD") { set(CURLOPT_NOBODY, 1L); }
    else if (request.method != "GET") {
        set(CURLOPT_POSTFIELDS, request.body.data());
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
    }
    set(CURLOPT_CUSTOMREQUEST, request.method.c_str());
    curl_slist* list = nullptr;
    const auto append = [&](const std::string& text) {
        auto* updated = curl_slist_append(list, text.c_str());
        if (!updated) return false;
        list = updated; return true;
    };
    // Пустой Content-Type подавляет неявный form-urlencoded у POST; выбор за плагином.
    if (!append("Expect:") || !append("Content-Type:")) { curl_slist_free_all(list); return HttpError{"worker_failed", "Cannot allocate HTTP headers", 0}; }
    for (const auto& header : request.headers) {
        // libcurl отличает пустое значение (;) от удаления заголовка (:).
        const auto line = header.name + (header.value.empty() ? ";" : ": " + header.value);
        if (!append(line)) { curl_slist_free_all(list); return HttpError{"worker_failed", "Cannot allocate HTTP headers", 0}; }
    }
    const std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(list, curl_slist_free_all);
    set(CURLOPT_HTTPHEADER, headers.get());
    if (configured != CURLE_OK) return HttpError{"worker_failed", "Cannot configure HTTP transport", configured};
    const auto result = curl_easy_perform(handle.get());
    if (transfer.too_large) return HttpError{"too_large", "HTTP response exceeded its body or header limit", result};
    if (transfer.bad_header) return HttpError{"protocol", "HTTP response has invalid headers", result};
    if (result != CURLE_OK) return HttpError{std::string(error_code(result)), curl_easy_strerror(result), result};
    long status = 0;
    const auto info = curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &status);
    if (info != CURLE_OK || status < 100 || status > 599) return HttpError{"protocol", "Invalid HTTP response status", info};
    if (!utf8::is_valid(transfer.response.body)) return HttpError{"invalid_utf8", "HTTP response body is not UTF-8", 0};
    transfer.response.status = static_cast<int>(status);
    return std::move(transfer.response);
}
}  // namespace b3ed::platform
