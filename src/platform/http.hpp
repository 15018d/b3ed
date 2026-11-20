// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Синхронный HTTP(S) только для отдельного помощника: DNS/TLS могут блокироваться.
#include <chrono>
#include <string>
#include <vector>
#include "core/result.hpp"

namespace b3ed::platform {
inline constexpr std::size_t kHttpBodyLimit = 524288;
inline constexpr std::size_t kHttpHeaderLimit = 65536;
inline constexpr std::size_t kHttpHeaderCount = 128;
struct HttpHeader { std::string name; std::string value; };
struct HttpRequest {
    std::string url;
    std::string method = "GET";
    std::vector<HttpHeader> headers;
    std::string body;
    std::size_t max_response_bytes = 262144;
    std::chrono::milliseconds timeout{5000};
};
struct HttpResponse {
    int status = 0;
    std::vector<HttpHeader> headers;
    std::string body;
};
struct HttpError { std::string code; std::string message; int system_code = 0; };
bool http_header_name(std::string_view name);
bool http_header_value(std::string_view value);
bool http_url_valid(std::string_view url);  // только разбор, без инициализации TLS/сети
Result<HttpResponse, HttpError> http_request(const HttpRequest& request);
}  // namespace b3ed::platform
