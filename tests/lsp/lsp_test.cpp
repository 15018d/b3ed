// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <fstream>
#include <thread>
#include <filesystem>
#include <string>

#include "lsp/client.hpp"
#include "lsp/protocol.hpp"
#include "lsp/servers.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::lsp;

TEST_CASE("lsp: message framing survives any split") {
    json::Object a;
    a.set("id", 1);
    a.set("text", "привет \"мир\"\n");
    const std::string stream = encode_message(a) + encode_message(json::Object{});
    for (std::size_t chunk = 1; chunk <= stream.size(); chunk += 7) {
        MessageReader r;
        std::vector<json::Value> got;
        for (std::size_t i = 0; i < stream.size(); i += chunk) {
            r.feed(std::string_view(stream).substr(i, chunk));
            for (;;) {
                auto m = r.next();
                REQUIRE(m);
                if (!*m) break;
                got.push_back(std::move(**m));
            }
        }
        REQUIRE(got.size() == 2);
        CHECK(*got[0].find("text")->as_string() == "привет \"мир\"\n");
    }
    MessageReader bad;
    bad.feed("Content-Length: x\r\n\r\n{}");
    CHECK_FALSE(bad.next());
    MessageReader noisy;  // сервер написал лог в stdout
    noisy.feed(std::string(9000, 'x'));
    CHECK_FALSE(noisy.next());
    MessageReader headers;  // другие заголовки и регистр — не помеха
    headers.feed("content-length: 2\r\nContent-Type: application/vscode-jsonrpc; charset=utf-8\r\n\r\n{}");
    auto h = headers.next();
    REQUIRE(h);
    CHECK(h->has_value());
}

TEST_CASE("lsp: URIs and positions") {
#ifndef _WIN32
    const std::filesystem::path p = "/tmp/b3ed dir/файл#1.c";
    const std::string uri = uri_from_path(p);
    CHECK(uri == "file:///tmp/b3ed%20dir/%D1%84%D0%B0%D0%B9%D0%BB%231.c");
    CHECK(path_from_uri(uri) == p);
    CHECK(path_from_uri("file://localhost/a/b") == std::filesystem::path("/a/b"));
#endif
    CHECK_FALSE(path_from_uri("https://example.com/x"));

    // "aé😀b": é — 2 байта/1 UTF-16, 😀 — 4 байта/2 UTF-16.
    const PieceTree text("x\naé😀b\n");
    const std::size_t b = text.size() - 2;  // перед 'b'
    const json::Value p8 = to_position(text, b, Encoding::kUtf8);
    const json::Value p16 = to_position(text, b, Encoding::kUtf16);
    CHECK(*p8.find("line")->as_integer() == 1);
    CHECK(*p8.find("character")->as_integer() == 7);
    CHECK(*p16.find("character")->as_integer() == 4);
    CHECK(from_position(text, p16, Encoding::kUtf16) == b);
    CHECK(from_position(text, p8, Encoding::kUtf8) == b);
    const auto r = from_range(text, to_range(text, 2, b, Encoding::kUtf16), Encoding::kUtf16);
    REQUIRE(r);
    CHECK(r->start == 2);
    CHECK(r->end == b);
    json::Object far;  // за концом — обрезается
    far.set("line", 99);
    far.set("character", 0);
    CHECK(from_position(text, far, Encoding::kUtf8) == text.size());

    CHECK(plain_text(json::Value("plain")) == "plain");
    auto md = json::parse(R"({"kind": "markdown", "value": "```cpp\nint f();\n```\nDoc"})");
    CHECK(plain_text(*md) == "int f();\nDoc");
}

TEST_CASE("lsp: server configuration") {
    std::vector<std::string> diags;
    auto user = json::parse(R"({
        "clangd": { "command": ["clangd", "--background-index"] },
        "pyright": false,
        "zls": { "command": ["zls"], "languages": ["zig"] },
        "broken": { "command": [] },
        "weird": 5
    })");
    const auto servers = configured_servers(*user, diags);
    CHECK(diags.size() == 2);
    REQUIRE(server_for(servers, "cpp"));
    CHECK(server_for(servers, "cpp")->command == std::vector<std::string>{"clangd", "--background-index"});
    CHECK(server_for(servers, "cpp")->root_markers.front() == "compile_commands.json");  // остальное — встроенное
    CHECK_FALSE(server_for(servers, "python"));
    CHECK(server_for(servers, "zig")->name == "zls");
    CHECK(lsp_language_id(*server_for(servers, "bash"), "bash") == "shellscript");

    test::TempDir dir;
    std::filesystem::create_directories(dir.path() / "proj" / "sub" / "src");
    { std::ofstream(dir.path() / "proj" / "sub" / "compile_commands.json") << "[]"; }
    const ServerSpec& clangd = *server_for(servers, "c");
    const auto file = dir.path() / "proj" / "sub" / "src" / "a.c";
    CHECK(find_root(clangd, file, dir.path() / "proj") == dir.path() / "proj" / "sub");
    CHECK(find_root(*server_for(servers, "zig"), file, dir.path() / "proj") == dir.path() / "proj");
    CHECK(find_root(*server_for(servers, "zig"), file, std::nullopt) == file.parent_path());
}

namespace {

// Поддельный сервер в памяти: отвечает синхронно, прямо из send().
class FakeServer final : public Transport {
public:
    std::vector<json::Value> received;
    bool fail_initialize = false;

    Status open() override { return {}; }
    Status send(std::string_view bytes) override {
        reader_.feed(bytes);
        for (;;) {
            auto m = reader_.next();
            if (!m || !*m) break;
            json::Value msg = std::move(**m);
            received.push_back(msg);
            const json::Value* id = msg.find("id");
            const json::Value* method = msg.find("method");
            if (!method) continue;  // ответ клиента на наш запрос
            const std::string& name = *method->as_string();
            if (name == "initialize") {
                if (fail_initialize) {
                    reply_error(*id, "no");
                } else {
                    auto r = json::parse(R"({"capabilities": {"positionEncoding": "utf-8", "hoverProvider": true,
                                            "definitionProvider": false}})");
                    reply(*id, *r);
                    // Сервер спрашивает настройки у клиента.
                    auto q = json::parse(R"({"jsonrpc":"2.0","id":"cfg","method":"workspace/configuration",
                                            "params":{"items":[{},{}]}})");
                    push(*q);
                }
            } else if (name == "echo") {
                reply(*id, *msg.find("params"));
            } else if (name == "fail") {
                reply_error(*id, "nope");
            } else if (name == "exit") {
                if (closed) closed(0);
            }
        }
        return {};
    }
    void push(const json::Value& m) {
        if (receive) receive(encode_message(m));
    }

private:
    void reply(const json::Value& id, const json::Value& result) {
        json::Object o;
        o.set("jsonrpc", "2.0");
        o.set("id", id);
        o.set("result", result);
        push(o);
    }
    void reply_error(const json::Value& id, const std::string& text) {
        json::Object e;
        e.set("code", -32600);
        e.set("message", text);
        json::Object o;
        o.set("jsonrpc", "2.0");
        o.set("id", id);
        o.set("error", std::move(e));
        push(o);
    }
    MessageReader reader_;
};

// Дождаться, пока писатель и сервер обменяются сообщениями.
void pump(Client& c, const std::function<bool()>& done) {
    for (int i = 0; i < 500 && !done(); ++i) {
        c.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    c.poll();
}

}  // namespace

TEST_CASE("lsp: client handshake, queued requests, replies to server requests, exit") {
    auto transport = std::make_unique<FakeServer>();
    FakeServer& server = *transport;
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {}}, std::move(transport));
    bool ready = false;
    std::vector<std::string> notifications;
    client.on_ready = [&] { ready = true; };
    client.on_notification = [&](const std::string& m, const json::Value&) { notifications.push_back(m); };
    std::string error;
    client.on_error = [&](const std::string& e) { error = e; };

    // Запрос до готовности — ждёт initialize.
    std::optional<json::Value> echoed;
    json::Object params;
    params.set("x", 42);
    client.request("echo", params, [&](const json::Value* r, const std::string&) { echoed = *r; });
    REQUIRE(client.start());
    pump(client, [&] { return echoed.has_value(); });
    CHECK(ready);
    CHECK(client.encoding() == Encoding::kUtf8);
    CHECK(client.has_capability("hoverProvider"));
    CHECK_FALSE(client.has_capability("definitionProvider"));
    REQUIRE(echoed);
    CHECK(*echoed->find("x")->as_integer() == 42);
    // Порядок у сервера: initialize, initialized, echo; ответ на workspace/configuration — массив null.
    const auto method_of = [](const json::Value& m) {
        const json::Value* x = m.find("method");
        return x ? *x->as_string() : std::string();
    };
    REQUIRE(server.received.size() >= 3);
    CHECK(method_of(server.received[0]) == "initialize");
    CHECK(method_of(server.received[1]) == "initialized");
    CHECK(method_of(server.received[2]) == "echo");
    pump(client, [&] { return std::ranges::any_of(server.received, [](const json::Value& m) { return m.find("result") != nullptr; }); });
    const auto cfg = std::ranges::find_if(server.received, [](const json::Value& m) { return m.find("result") != nullptr; });
    REQUIRE(cfg != server.received.end());
    CHECK(cfg->find("result")->as_array()->size() == 2);

    std::string failed;
    client.request("fail", json::Object{}, [&](const json::Value* r, const std::string& e) { failed = r ? "?" : e; });
    pump(client, [&] { return !failed.empty(); });
    CHECK(failed == "nope");

    json::Object diag;
    diag.set("jsonrpc", "2.0");
    diag.set("method", "textDocument/publishDiagnostics");
    diag.set("params", json::Object{});
    server.push(diag);
    pump(client, [&] { return !notifications.empty(); });
    CHECK(notifications == std::vector<std::string>{"textDocument/publishDiagnostics"});

    client.stop();  // shutdown + exit → сервер «закрылся»
    pump(client, [&] { return client.state() == Client::State::kStopped; });
    CHECK(error.empty());  // ожидаемое завершение — не ошибка
}

TEST_CASE("lsp: failed initialize and a crashing server are reported") {
    auto transport = std::make_unique<FakeServer>();
    transport->fail_initialize = true;
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {}}, std::move(transport));
    std::string error;
    client.on_error = [&](const std::string& e) { error = e; };
    std::string pending;
    client.request("echo", json::Object{}, [&](const json::Value* r, const std::string& e) { pending = r ? "ok" : e; });
    REQUIRE(client.start());
    pump(client, [&] { return !error.empty(); });
    CHECK(error.find("initialize failed: no") != std::string::npos);
    CHECK(client.state() == Client::State::kStopped);
}
