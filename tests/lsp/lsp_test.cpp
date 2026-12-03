// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>
#include "platform/fs.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

#include "lsp/client.hpp"
#include "lsp/completion.hpp"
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
    headers.feed(
        "content-length: 2\r\nContent-Type: application/vscode-jsonrpc; charset=utf-8\r\n\r\n{}");
    auto h = headers.next();
    REQUIRE(h);
    CHECK(h->has_value());
}

TEST_CASE("lsp: malformed file URIs cannot produce truncated or invalid UTF-8 paths") {
    for (const auto* uri : {"file:///C:/name%00suffix", "file:///C:/%FF", "file:///C:/%C0%AF",
                            "file:///C:/%ED%A0%80", "file:///C:/%F4%90%80%80"}) {
        CAPTURE(std::string_view(uri));
        CHECK_FALSE(path_from_uri(uri));
    }
}

TEST_CASE("lsp: URIs and positions") {
#ifdef _WIN32
    const auto p = fs::from_utf8("C:/tmp/b3ed dir/файл#1.c");
#else
    const std::filesystem::path p = "/tmp/b3ed dir/файл#1.c";
#endif
    const std::string uri = uri_from_path(p);
#ifdef _WIN32
    CHECK(uri == "file:///C:/tmp/b3ed%20dir/%D1%84%D0%B0%D0%B9%D0%BB%231.c");
#else
    CHECK(uri == "file:///tmp/b3ed%20dir/%D1%84%D0%B0%D0%B9%D0%BB%231.c");
#endif
    CHECK(path_from_uri(uri) == p);
    CHECK(path_from_uri("file://localhost/a/b") == std::filesystem::path("/a/b"));
    CHECK(path_from_uri("FILE://LOCALHOST/a/b") == std::filesystem::path("/a/b"));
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
    CHECK(server_for(servers, "cpp")->command ==
          std::vector<std::string>{"clangd", "--background-index"});
    CHECK(server_for(servers, "cpp")->root_markers.front() ==
          "compile_commands.json");  // остальное — встроенное
    CHECK_FALSE(server_for(servers, "python"));
    CHECK(server_for(servers, "zig")->name == "zls");
    CHECK(lsp_language_id(*server_for(servers, "bash"), "bash") == "shellscript");

    test::TempDir dir;
    std::filesystem::create_directories(dir.path() / "proj" / "sub" / "src");
    {
        std::ofstream(dir.path() / "proj" / "sub" / "compile_commands.json") << "[]";
    }
    const ServerSpec& clangd = *server_for(servers, "c");
    const auto file = dir.path() / "proj" / "sub" / "src" / "a.c";
    CHECK(find_root(clangd, file, dir.path() / "proj") == dir.path() / "proj" / "sub");
    CHECK(find_root(*server_for(servers, "zig"), file, dir.path() / "proj") == dir.path() / "proj");
    CHECK(find_root(*server_for(servers, "zig"), file, std::nullopt) == file.parent_path());
}

TEST_CASE("lsp: C and C++ share a server and honor command overrides") {
    std::vector<std::string> diagnostics;
    const auto config = json::parse(R"({"clangd":{"command":["custom-c-server","--stdio"]}})");
    REQUIRE(config);
    const auto servers = configured_servers(*config, diagnostics);
    CHECK(diagnostics.empty());
    const auto* c = server_for(servers, "c");
    const auto* cpp = server_for(servers, "cpp");
    REQUIRE(c);
    REQUIRE(cpp);
    CHECK(c == cpp);
    CHECK(c->command == std::vector<std::string>{"custom-c-server", "--stdio"});
    CHECK(lsp_language_id(*c, "c") == "c");
    CHECK(lsp_language_id(*cpp, "cpp") == "cpp");
    const auto disabled = json::parse(R"({"clangd":false})");
    REQUIRE(disabled);
    const auto remaining = configured_servers(*disabled, diagnostics);
    CHECK_FALSE(server_for(remaining, "c"));
    CHECK_FALSE(server_for(remaining, "cpp"));
}

TEST_CASE("lsp: Java has a built-in server, project roots and user overrides") {
    std::vector<std::string> diagnostics;
    const auto* java = server_for(builtin_servers(), "java");
    REQUIRE(java);
    CHECK(java->name == "jdtls");
    CHECK(java->command == std::vector<std::string>{"jdtls", "-data", "${workspaceStorage}"});
    const test::TempDir dir;
    std::filesystem::create_directories(dir.path() / "src/main/java");
    for (const auto* marker : {"pom.xml", "settings.gradle.kts", ".project"}) {
        std::ofstream(dir.path() / marker) << "";
        CHECK(find_root(*java, dir.path() / "src/main/java/Main.java", std::nullopt) == dir.path());
        std::filesystem::remove(dir.path() / marker);
    }
    const auto custom = json::parse(R"({"jdtls":{"command":["my-jdtls","-data","/custom/workspace"]}})");
    REQUIRE(custom);
    const auto servers = configured_servers(*custom, diagnostics);
    REQUIRE(server_for(servers, "java"));
    CHECK(server_for(servers, "java")->command.front() == "my-jdtls");
    const auto disabled = json::parse(R"({"jdtls":false})");
    REQUIRE(disabled);
    CHECK_FALSE(server_for(configured_servers(*disabled, diagnostics), "java"));
    CHECK(diagnostics.empty());
}

TEST_CASE("lsp: workspace storage isolates roots and concurrent windows and is reused after release") {
    const test::TempDir dir;
    const auto* java = server_for(builtin_servers(), "java");
    REQUIRE(java);
    const auto root = dir.path() / "a/project with spaces";
    auto first = prepare_command(*java, root, dir.path() / "state");
    REQUIRE(first);
    REQUIRE(first->argv.size() == 3);
    const auto storage = first->argv[2];
    CHECK(std::filesystem::path(storage).is_absolute());
    auto concurrent = prepare_command(*java, root, dir.path() / "state");
    REQUIRE(concurrent);
    CHECK(concurrent->argv[2] != storage);
    auto different = prepare_command(*java, dir.path() / "b/project with spaces", dir.path() / "state");
    REQUIRE(different);
    CHECK(different->argv[2] != storage);
    first->storage_lock.reset();
    const auto reused = prepare_command(*java, root, dir.path() / "state");
    REQUIRE(reused);
    CHECK(reused->argv[2] == storage);
    CHECK_FALSE(prepare_command(*java, root, std::nullopt));
    const auto* clangd = server_for(builtin_servers(), "c");
    REQUIRE(clangd);
    const auto plain = prepare_command(*clangd, root, std::nullopt);
    REQUIRE(plain);
    CHECK(plain->argv == clangd->command);
    CHECK_FALSE(plain->storage_lock);
}

namespace {

// Поддельный сервер в памяти: отвечает синхронно, прямо из send().
class FakeServer final : public Transport {
public:
    std::vector<json::Value> messages() const {
        const std::lock_guard lock(mutex_);
        return received_;
    }
    bool fail_initialize = false;
    bool ignore_initialize = false;
    std::atomic<bool> block_writes{false};
    std::atomic<bool> writing{false};
    std::atomic<bool> fail_write{false};

    Status open() override { return {}; }
    void abort() override {
        const std::scoped_lock lock(block_mutex_);
        aborted_ = true;
        block_cv_.notify_all();
    }
    Status send(std::string_view bytes) override {
        if (fail_write) return Error{0, std::string(2 * 1024 * 1024, 'w')};
        if (block_writes) {
            std::unique_lock lock(block_mutex_);
            writing = true;
            block_cv_.wait(lock, [&] { return aborted_; });
            return Error{0, "aborted"};
        }
        reader_.feed(bytes);
        for (;;) {
            auto m = reader_.next();
            if (!m || !*m) break;
            json::Value msg = std::move(**m);
            {
                const std::lock_guard lock(mutex_);
                received_.push_back(msg);
            }
            const json::Value* id = msg.find("id");
            const json::Value* method = msg.find("method");
            if (!method) continue;  // ответ клиента на наш запрос
            const std::string& name = *method->as_string();
            if (name == "initialize") {
                if (ignore_initialize) continue;
                if (fail_initialize) {
                    reply_error(*id, "no");
                } else {
                    auto r = json::parse(
                        R"({"capabilities": {"positionEncoding": "utf-8", "hoverProvider": true,
                                            "definitionProvider": false}})");
                    reply(*id, *r);
                    // Сервер спрашивает настройки у клиента.
                    auto q = json::parse(
                        R"({"jsonrpc":"2.0","id":"cfg","method":"workspace/configuration",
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
    std::mutex block_mutex_;
    std::condition_variable block_cv_;
    bool aborted_ = false;
    MessageReader reader_;
    mutable std::mutex mutex_;
    std::vector<json::Value> received_;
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
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {}},
                  std::move(transport));
    bool ready = false;
    std::vector<std::string> notifications;
    client.on_ready = [&] { ready = true; };
    client.on_notification = [&](const std::string& m, const json::Value&) {
        notifications.push_back(m);
    };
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
    // Порядок у сервера: initialize, initialized, echo; ответ на workspace/configuration — массив
    // null.
    const auto method_of = [](const json::Value& m) {
        const json::Value* x = m.find("method");
        return x ? *x->as_string() : std::string();
    };
    const auto received = server.messages();
    REQUIRE(received.size() >= 3);
    CHECK(method_of(received[0]) == "initialize");
    CHECK(method_of(received[1]) == "initialized");
    CHECK(method_of(received[2]) == "echo");
    pump(client, [&] {
        return std::ranges::any_of(
            server.messages(), [](const json::Value& m) { return m.find("result") != nullptr; });
    });
    const auto replies = server.messages();
    const auto cfg = std::ranges::find_if(
        replies, [](const json::Value& m) { return m.find("result") != nullptr; });
    REQUIRE(cfg != replies.end());
    CHECK(cfg->find("result")->as_array()->size() == 2);

    std::string failed;
    client.request("fail", json::Object{},
                   [&](const json::Value* r, const std::string& e) { failed = r ? "?" : e; });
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
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {}},
                  std::move(transport));
    std::string error;
    client.on_error = [&](const std::string& e) { error = e; };
    std::string pending;
    client.request("echo", json::Object{},
                   [&](const json::Value* r, const std::string& e) { pending = r ? "ok" : e; });
    REQUIRE(client.start());
    pump(client, [&] { return !error.empty(); });
    CHECK(error.find("initialize failed: no") != std::string::npos);
    CHECK_FALSE(pending.empty());
    CHECK(client.state() == Client::State::kStopped);
}

TEST_CASE("lsp: snippets expand to text and a placeholder to select") {
    auto s = expand_snippet("square(${1:int x})");
    CHECK(s.text == "square(int x)");
    REQUIRE(s.placeholder);
    CHECK(s.text.substr(s.placeholder->first, s.placeholder->second - s.placeholder->first) ==
          "int x");

    s = expand_snippet("for (${1:i} = 0; $1 < ${2:n}; ++$1) {\n\t$0\n}");
    CHECK(s.text == "for (i = 0; i < n; ++i) {\n\t\n}");  // повтор позиции сохраняет её значение
    CHECK(s.placeholder == std::pair<std::size_t, std::size_t>{5, 6});

    s = expand_snippet("f(${1:a, ${2:b}})$0");
    CHECK(s.text == "f(a, b)");
    CHECK(s.placeholder == std::pair<std::size_t, std::size_t>{2, 6});

    s = expand_snippet("${1|one,two|} \\$x ${TM_FILENAME:file} $HOME");
    CHECK(s.text == "one $x file HOME");
    CHECK(expand_snippet("foo()$0").placeholder ==
          std::nullopt);  // $0 в конце — просто каретка в конце
    CHECK(expand_snippet("price $ 5").text == "price $ 5");
}

TEST_CASE("lsp: completion items and ranking") {
    const PieceTree text("#include <x>\nint main() { squ }\n");
    auto result = json::parse(R"json({"isIncomplete": true, "items": [
        {"label": " square(int x)", "filterText": "square", "kind": 3, "detail": "int", "sortText": "2",
         "insertTextFormat": 2,
         "textEdit": {"range": {"start": {"line": 1, "character": 13}, "end": {"line": 1, "character": 16}},
                      "newText": "square(${1:int x})"},
         "additionalTextEdits": [{"range": {"start": {"line": 1, "character": 0}, "end": {"line": 1, "character": 0}},
                                  "newText": "#include <math.h>\n"}]},
        {"label": "squash", "kind": 6, "sortText": "1"},
        {"label": "struct", "kind": 14, "insertText": "struct "},
        {"label": ""}
    ]})json");
    REQUIRE(result);
    const CompletionList list = parse_completion(*result, text, Encoding::kUtf16);
    CHECK(list.incomplete);
    REQUIRE(list.items.size() == 3);
    const CompletionItem& sq = list.items[0];
    CHECK(sq.kind == "fn");
    CHECK(sq.insert == "square(int x)");
    REQUIRE(sq.edit_start);
    CHECK(*sq.edit_start == text.line_start(1) + 13);
    REQUIRE(sq.additional.size() == 1);
    CHECK(sq.additional[0].start == text.line_start(1));
    CHECK(list.items[2].insert == "struct ");

    auto ranked = rank_completion(list.items, "squ");
    REQUIRE(ranked.size() == 2);
    CHECK(list.items[ranked[0].index].label ==
          "squash");  // оба начинаются с "squ": порядок — sortText
    ranked = rank_completion(list.items, "sqre");
    REQUIRE(ranked.size() == 1);
    CHECK(list.items[ranked[0].index].filter == "square");
    CHECK(rank_completion(list.items, "").size() == 3);
    CHECK(rank_completion(list.items, "zz").empty());
    CHECK(parse_completion(json::Value(nullptr), text, Encoding::kUtf8).items.empty());
}

TEST_CASE("lsp: completion ranges follow typing and deletion while a reply is pending") {
    const PieceTree text("squTAIL\nend");
    auto reply = json::parse(R"({"items":[{"label":"square","textEdit":{
        "range":{"start":{"line":0,"character":0},"end":{"line":0,"character":7}},"newText":"square"},
        "additionalTextEdits":[{"range":{"start":{"line":1,"character":3},"end":{"line":1,"character":3}},"newText":"!"}]}]})");
    REQUIRE(reply);
    auto list = parse_completion(*reply, text, Encoding::kUtf8);
    REQUIRE(list.items.size() == 1);
    const TextChange changes[] = {{3, 0, 3}, {4, 2, 0}};
    rebase_completion(list, changes);
    CHECK(list.items[0].edit_start == 0);
    CHECK(list.items[0].edit_end == 8);
    REQUIRE(list.items[0].additional.size() == 1);
    CHECK(list.items[0].additional[0].start == text.size() + 1);
    CHECK(list.items[0].additional[0].end == text.size() + 1);
}

TEST_CASE("lsp: signature parameter offsets are UTF-16, with per-signature override") {
    auto reply = json::parse(R"json({"activeParameter":0,"signatures":[{
        "label":"f(😀, int x)","activeParameter":1,
        "documentation":{"kind":"plaintext","value":"docs"},
        "parameters":[{"label":"😀"},{"label":[6,11]}]}]})json");
    REQUIRE(reply);
    const auto help = parse_signature_help(*reply);
    CHECK(help.text == "f(😀, int x)\ndocs");
    REQUIRE(help.parameter);
    CHECK(help.text.substr(help.parameter->first, help.parameter->second - help.parameter->first) ==
          "int x");
    CHECK(parse_signature_help(json::Value(nullptr)).text.empty());
    reply = json::parse(
        R"json({"activeParameter":9,"signatures":[{"label":"f(x)","parameters":[{"label":"x"}]}]})json");
    REQUIRE(reply);
    CHECK_FALSE(parse_signature_help(*reply).parameter);
}

TEST_CASE("lsp: malformed snippet nesting and large tab stops are bounded") {
    CHECK(expand_snippet("${999999999999999999999:value}").text == "value");
    std::string nested;
    for (int i = 0; i < 10000; ++i) nested += "${1:";
    nested += "value";
    nested.append(10000, '}');
    CHECK(expand_snippet(nested).text.empty());
}

TEST_CASE("lsp: malformed edits are ignored and insert-replace uses the insert range") {
    const PieceTree text("squTAIL");
    auto reply = json::parse(R"json([
        {"label":"bad","textEdit":{"newText":"bad"}},
        {"label":"bad","textEdit":{"range":{"start":{"line":0,"character":0},"end":{"line":0,"character":3}}}},
        {"label":"square","textEdit":{"newText":"square",
         "insert":{"start":{"line":0,"character":0},"end":{"line":0,"character":3}},
         "replace":{"start":{"line":0,"character":0},"end":{"line":0,"character":7}}},
         "additionalTextEdits":[{"range":{"start":{"line":0,"character":0},"end":{"line":0,"character":3}}}]},
        {"label":"empty","insertText":""}
    ])json");
    REQUIRE(reply);
    const auto list = parse_completion(*reply, text, Encoding::kUtf8);
    REQUIRE(list.items.size() == 2);
    CHECK(list.items[0].edit_start == 0);
    CHECK(list.items[0].edit_end == 3);
    CHECK(list.items[0].additional.empty());
    CHECK(list.items[1].insert.empty());
}

TEST_CASE("lsp: signature ranges reject invalid UTF-16 boundaries and span newlines") {
    const auto parameter = [](std::string_view offsets) {
        const std::string value =
            std::string(R"json({"signatures":[{"label":"f(😀,\nx)","parameters":[{"label":)json") +
            std::string(offsets) + "}]}]}";
        const auto parsed = json::parse(value);
        REQUIRE(parsed);
        return parse_signature_help(*parsed).parameter;
    };
    CHECK_FALSE(parameter("[3,4]"));  // середина суррогатной пары
    CHECK_FALSE(parameter("[0,99]"));
    CHECK_FALSE(parameter("[-1,2]"));
    CHECK(parameter("[6,7]") == std::pair<std::size_t, std::size_t>{8, 9});
}

TEST_CASE("lsp: deferred workspace edit replies are sent once and expire with the client") {
    Client::EditReply deferred;
    auto transport = std::make_unique<FakeServer>();
    FakeServer& server = *transport;
    {
        Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {}},
                      std::move(transport));
        client.on_apply_edit = [&](const json::Value& params, Client::EditReply reply) {
            REQUIRE(params.find("edit"));
            deferred = std::move(reply);
        };
        REQUIRE(client.start());
        pump(client, [&] {
            return client.state() == Client::State::kRunning &&
                   std::ranges::any_of(server.messages(), [](const json::Value& message) {
                       return message.find("result") != nullptr;
                   });
        });
        const auto request = json::parse(
            R"({"jsonrpc":"2.0","id":"edit","method":"workspace/applyEdit","params":{"edit":{}}})");
        REQUIRE(request);
        server.push(*request);
        pump(client, [&] { return static_cast<bool>(deferred); });
        const auto count = [&] {
            return std::ranges::count_if(server.messages(), [](const json::Value& message) {
                const auto* id = message.find("id");
                return id && id->as_string() && *id->as_string() == "edit";
            });
        };
        CHECK(count() == 0);
        json::Object result;
        result.set("applied", true);
        deferred(result);
        deferred(result);
        pump(client, [&] { return count() != 0; });
        CHECK(count() == 1);
        // Ещё один отложенный ответ переживает источник: вызов после деструктора безопасен.
        deferred = {};
        server.push(*request);
        pump(client, [&] { return static_cast<bool>(deferred); });
    }
    REQUIRE(deferred);
    deferred(json::Object{});
}

TEST_CASE("lsp: workspace edits without a handler are rejected explicitly") {
    auto transport = std::make_unique<FakeServer>();
    FakeServer& server = *transport;
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {}},
                  std::move(transport));
    REQUIRE(client.start());
    pump(client, [&] {
        return client.state() == Client::State::kRunning &&
               std::ranges::any_of(server.messages(), [](const json::Value& message) {
                   return message.find("result") != nullptr;
               });
    });
    const auto request = json::parse(
        R"({"jsonrpc":"2.0","id":"blocked","method":"workspace/applyEdit","params":{"edit":{}}})");
    REQUIRE(request);
    server.push(*request);
    const auto find_reply = [&]() -> std::optional<json::Value> {
        for (const auto& message : server.messages()) {
            const auto* id = message.find("id");
            if (id && id->as_string() && *id->as_string() == "blocked") return message;
        }
        return std::nullopt;
    };
    pump(client, [&] { return find_reply().has_value(); });
    const auto reply = find_reply();
    REQUIRE(reply);
    const auto* result = reply->find("result");
    REQUIRE(result);
    REQUIRE(result->find("applied"));
    CHECK(result->find("applied")->as_bool() == false);
}

TEST_CASE("lsp: cancellation, deadlines and stop release pending handlers") {
    auto transport = std::make_unique<FakeServer>();
    auto& server = *transport;
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {},
                   .request_timeout = std::chrono::milliseconds(50), .max_pending = 4}, std::move(transport));
    auto held = std::make_shared<int>(42);
    std::weak_ptr<int> weak = held;
    bool cancelled_called = false;
    const auto cancelled = client.request("never", {}, [held, &cancelled_called](const auto*, const auto&) {
        cancelled_called = true;
    });
    held.reset();
    REQUIRE_FALSE(weak.expired());
    client.cancel(cancelled);  // ещё до initialize: не должен попасть на сервер
    CHECK(weak.expired());
    REQUIRE(client.start());
    pump(client, [&] { return client.state() == Client::State::kRunning; });
    CHECK_FALSE(cancelled_called);
    CHECK(std::ranges::none_of(server.messages(), [](const json::Value& m) {
        const auto* method = m.find("method");
        return method && method->as_string() && *method->as_string() == "never";
    }));
    int timed_out = 0;
    const auto id = client.request("silent", {}, [&](const auto* result, const std::string& error) {
        CHECK(result == nullptr);
        CHECK(error.find("timed out") != std::string::npos);
        ++timed_out;
    });
    REQUIRE(client.next_deadline());
    pump(client, [&] { return timed_out != 0; });
    CHECK(timed_out == 1);
    json::Object late;
    late.set("id", id);
    late.set("result", 42);
    server.push(late);
    client.poll();
    CHECK(timed_out == 1);

    held = std::make_shared<int>(1);
    weak = held;
    int stopped = 0;
    client.request("silent", {}, [held, &stopped](const auto* result, const std::string& error) {
        CHECK(result == nullptr);
        CHECK_FALSE(error.empty());
        ++stopped;
    });
    held.reset();
    client.stop();
    CHECK(stopped == 1);
    CHECK(weak.expired());
}

TEST_CASE("lsp: pending quota rejects excess requests and initialization expires") {
    SUBCASE("pending quota") {
        auto transport = std::make_unique<FakeServer>();
        Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {},
                       .max_pending = 2}, std::move(transport));
        REQUIRE(client.start());
        pump(client, [&] { return client.state() == Client::State::kRunning; });
        CHECK(client.request("silent", {}, {}) != 0);
        CHECK(client.request("silent", {}, {}) != 0);
        int rejected = 0;
        CHECK(client.request("silent", {}, [&](const auto*, const std::string& error) {
            CHECK_FALSE(error.empty());
            ++rejected;
        }) == 0);
        CHECK(rejected == 1);
        CHECK(client.state() == Client::State::kRunning);
    }
    SUBCASE("initialize deadline") {
        auto transport = std::make_unique<FakeServer>();
        transport->ignore_initialize = true;
        Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {},
                       .initialize_timeout = std::chrono::milliseconds(20)}, std::move(transport));
        int failed = 0;
        client.request("silent", {}, [&](const auto*, const std::string&) { ++failed; });
        REQUIRE(client.start());
        pump(client, [&] { return client.state() == Client::State::kStopped; });
        CHECK(client.state() == Client::State::kStopped);
        CHECK(failed == 1);
    }
}

TEST_CASE("lsp: blocked transport is aborted before writer join") {
    auto transport = std::make_unique<FakeServer>();
    auto& server = *transport;
    auto client = std::make_unique<Client>(Client::Options{
        .name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {}}, std::move(transport));
    REQUIRE(client->start());
    pump(*client, [&] { return client->state() == Client::State::kRunning; });
    server.block_writes = true;
    client->notify("blocked", {});
    pump(*client, [&] { return server.writing.load(); });
    REQUIRE(server.writing);
    bool expired = false;
    SUBCASE("destroy immediately") {}
    SUBCASE("a prior stop already exhausted the grace period") {
        client->stop();
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        expired = true;
    }
    const auto before = Client::Clock::now();
    client.reset();
    const auto elapsed = Client::Clock::now() - before;
    CHECK(elapsed < std::chrono::seconds(2));
    if (expired) CHECK(elapsed < std::chrono::milliseconds(250));
}

TEST_CASE("lsp: queue overflow disconnects instead of dropping document changes") {
    auto transport = std::make_unique<FakeServer>();
    auto& server = *transport;
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {},
                   .max_queue_bytes = 32768}, std::move(transport));
    int errors = 0;
    client.on_error = [&](const std::string&) { ++errors; };
    REQUIRE(client.start());
    pump(client, [&] { return client.state() == Client::State::kRunning; });
    SUBCASE("in-flight output is charged to the budget") {
        server.block_writes = true;
        client.notify("textDocument/didChange", std::string(20000, 'x'));
        pump(client, [&] { return server.writing.load(); });
        REQUIRE(server.writing);
        client.notify("textDocument/didChange", std::string(20000, 'y'));
    }
    SUBCASE("incoming data") {
        server.receive(encode_message(std::string(40000, 'x')));
    }
    client.poll();
    CHECK(client.state() == Client::State::kStopped);
    CHECK(errors == 1);
    client.poll();
    CHECK(errors == 1);
}

TEST_CASE("lsp: polling is bounded and every log source respects the byte cap") {
    auto transport = std::make_unique<FakeServer>();
    auto& server = *transport;
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {},
                   .poll_batch = 2}, std::move(transport));
    REQUIRE(client.start());
    pump(client, [&] { return client.state() == Client::State::kRunning; });
    int count = 0;
    client.on_notification = [&](const std::string&, const json::Value&) { ++count; };
    json::Object notification;
    notification.set("method", "test");
    for (int i = 0; i < 5; ++i) server.push(notification);
    client.poll();
    CHECK(count == 2);
    client.poll();
    CHECK(count == 4);
    client.poll();
    CHECK(count == 5);
    server.log(std::string(2 * 1024 * 1024, 'x'));
    CHECK(client.log_text().size() == 1024 * 1024);
    for (int i = 0; i < 40000; ++i) server.receive("Content-Length: nope\r\n\r\n");
    const auto log = client.log_text();
    CHECK(log.size() <= 1024 * 1024);
    CHECK(log.ends_with("LSP: bad Content-Length 'nope'\n"));
    server.fail_write = true;
    client.notify("write failure", {});
    pump(client, [&] { return client.state() == Client::State::kStopped; });
    CHECK(client.log_text().size() == 1024 * 1024);
    CHECK(client.log_text().ends_with("www\n"));
}

#ifndef _WIN32
TEST_CASE("lsp: process transport interrupts a full pipe held by a server child") {
    std::string command;
    SUBCASE("leader is still running") { command = "sleep 10 & wait"; }
    SUBCASE("exited leader left a child holding stdin") {
        command = "exec 3<&0; sleep 10 <&3 >/dev/null 2>&1 & exit 0";
    }
    auto client = std::make_unique<Client>(Client::Options{.name = "blocked", .root = "/tmp",
                   .initialization_options = std::string(2 * 1024 * 1024, 'x'), .wake = [] {}},
                  process_transport({.argv = {"sh", "-c", command}}));
    REQUIRE(client->start());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const auto before = Client::Clock::now();
    client.reset();
    CHECK(Client::Clock::now() - before < std::chrono::seconds(2));
}
#endif

TEST_CASE("lsp: final replies are drained in bounded batches before reporting server exit") {
    auto transport = std::make_unique<FakeServer>();
    auto& server = *transport;
    Client client({.name = "fake", .root = "/tmp", .initialization_options = {}, .wake = [] {},
                   .poll_batch = 2}, std::move(transport));
    REQUIRE(client.start());
    pump(client, [&] { return client.state() == Client::State::kRunning; });
    bool answered = false;
    const auto id = client.request("silent", {}, [&](const json::Value* result, const std::string&) {
        REQUIRE(result);
        CHECK(result->as_integer() == 42);
        answered = true;
    });
    int errors = 0;
    int received = 0;
    client.on_error = [&](const std::string&) { ++errors; };
    client.on_notification = [&](const std::string&, const json::Value&) { ++received; };
    json::Object notification;
    notification.set("method", "test");
    for (int i = 0; i < 4; ++i) server.push(notification);
    json::Object reply;
    reply.set("id", id);
    reply.set("result", 42);
    server.push(reply);
    server.closed(1);
    client.poll();
    CHECK(received == 2);
    CHECK_FALSE(answered);
    CHECK(errors == 0);
    client.poll();
    CHECK(received == 4);
    CHECK(errors == 0);
    client.poll();
    CHECK(answered);
    CHECK(errors == 1);
    CHECK(client.state() == Client::State::kStopped);
}
