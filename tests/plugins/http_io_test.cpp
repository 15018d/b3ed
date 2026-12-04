// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// HTTP-контракт проверяется на локальных серверах, включая TLS и управляемый DNS.
#include <doctest/doctest.h>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>
#include "plugins/http_io.hpp"
#include "plugins/effects.hpp"
#include "plugins/runtime.hpp"
#include "plugins/service.hpp"
#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "tests/source_path.hpp"
#ifdef _WIN32
#include "platform/windows.hpp"
#endif

using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;
namespace {
bool wait_until(const std::function<bool()>& condition) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (std::chrono::steady_clock::now() < deadline) { if (condition()) return true; std::this_thread::sleep_for(5ms); }
    return false;
}
std::string code(const json::Value& value) {
    const auto* error = value.find("error"); const auto* item = error ? error->find("code") : nullptr;
    return item && item->as_string() ? *item->as_string() : "";
}
json::Value options(std::string url, int timeout = 5000) {
    json::Object value; value.set("url", std::move(url)); value.set("timeout_ms", timeout); return value;
}
constexpr auto kManifest = R"({"api_version":1,"id":"http","name":"HTTP","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})";
constexpr auto kScript = R"(
local n=0
b3ed.register_command('test',function(ctx,args)
    if args.mode=='probe' then b3ed.status('alive:'..n);return end
    if args.mode=='crash' then while true do end end
    if args.mode=='cancel' then b3ed.cancel_task('http');return end
    b3ed.start_task({id='http'},function()
        n=n+1
        local value=b3ed.http_request(args.options)
        if args.twice then value=b3ed.http_request(args.options) end
        return value
    end,function(original,answer)
        assert(answer.ok,answer.error)
        local value=answer.value
        if value.ok then b3ed.status('http:'..value.status..':'..value.body)
        else b3ed.status('error:'..value.error.code) end
    end)
end)
)";
Context context(std::int64_t version = 0) {
    json::Object metadata; metadata.set("buffer", 1); metadata.set("version", version); metadata.set("text", "source"); metadata.set("path", "a.txt");
    Context value; value.metadata = std::move(metadata); return value;
}
struct VM {
    test::TempDir dir;
    std::unique_ptr<Runtime> runtime;
    explicit VM(std::string_view script = kScript) {
        std::ofstream(dir.path() / "main.lua") << script;
        auto manifest = parse_manifest(kManifest); REQUIRE(manifest); manifest->root = dir.path();
        runtime = std::make_unique<Runtime>(std::move(*manifest)); REQUIRE(call("activate").find("ok")->as_bool() == true);
    }
    json::Value call(std::string method, json::Value args = json::Object{}, std::int64_t token = 0, const json::Value* io = nullptr) const {
        json::Object request; request.set("method", std::move(method)); request.set("name", "test"); request.set("context", context().metadata);
        request.set("args", std::move(args)); request.set("token", token); if (io) request.set("io_result", *io); return runtime->call(request);
    }
};
}
TEST_CASE("plugin HTTP: options validate schemes, headers, body and deadlines") {
    auto normal = parse_http_request(options("https://example.test/a?q=x")); REQUIRE(normal);
    CHECK(normal->method == "GET"); CHECK(normal->max_response_bytes == 262144); CHECK(normal->timeout == 5s);
    CHECK(parse_http_request(http_request_value(*normal)));
    for (const auto* text : {
        R"({"url":"file:///etc/passwd"})", R"({"url":"http://user:pass@example.test"})", R"({"url":"http://example.test/#x"})",
        R"({"url":"http://"})", R"({"url":"http://example.test/\u0000"})", R"({"url":"http://example.test/a b"})",
        R"({"url":"http://example.test:bad/"})", R"({"url":"http://example.test:65536/"})", R"({"url":"http://[invalid]/"})",
        R"({"url":"http://example.test","method":"CONNECT"})", R"({"url":"http://example.test","body":"wrong"})",
        R"({"url":"http://example.test","timeout_ms":0})", R"({"url":"http://example.test","timeout_ms":30001})",
        R"({"url":"http://example.test","max_response_bytes":524289})", R"({"url":"http://example.test","extra":true})",
        R"({"url":"http://example.test","headers":[{"name":"X","value":"a\r\nb"}]})",
        R"({"url":"http://example.test","headers":[{"name":"Content-Length","value":"2"}]})"}) {
        CAPTURE(text); const auto value = json::parse(text); REQUIRE(value); CHECK_FALSE(parse_http_request(*value));
    }
    auto large = options("http://example.test"); large.as_object()->set("method", "POST"); large.as_object()->set("body", std::string(262145, 'x'));
    CHECK_FALSE(parse_http_request(large));
}
TEST_CASE("plugin HTTP: continuations require a valid result and cannot mix IO kinds") {
    VM vm; json::Object args; args.set("options", options("http://example.test"));
    const auto plan = plan_effects(vm.call("command", std::move(args)), "source"); REQUIRE(plan); REQUIRE(plan->tasks.size() == 1);
    const auto token = plan->tasks.front().token;
    const auto pending = vm.call("task_step", json::Object{}, token); REQUIRE(pending.find("task_http_request")); CHECK(parse_task_wait(pending));
    CHECK_FALSE(vm.call("task_step", json::Object{}, token).find("ok")->as_bool().value_or(true));
    auto mixed = pending; mixed.as_object()->set("task_wait_ms", 1); CHECK_FALSE(parse_task_wait(mixed));
    const auto bad = json::parse(R"({"ok":true,"status":200,"body":"x","headers":{}})"); REQUIRE(bad);
    CHECK_FALSE(valid_http_result(*bad, 1)); CHECK_FALSE(vm.call("task_step", json::Object{}, token, &*bad).find("ok")->as_bool().value_or(true));
    const auto good = json::parse(R"({"ok":true,"status":503,"body":"x","headers":[]})"); REQUIRE(good);
    const auto done = plan_effects(vm.call("task_step", json::Object{}, token, &*good), "source"); REQUIRE(done); CHECK(done->status == "http:503:x");
    CHECK_FALSE(vm.call("task_step", json::Object{}, token, &*good).find("ok")->as_bool().value_or(true));
}
TEST_CASE("plugin HTTP: non-work and non-yieldable calls are catchable without disabling Lua") {
    VM vm(R"(
        assert(not pcall(b3ed.http_request,{url='http://example.test'}))
        b3ed.register_command('test',function()
            assert(not pcall(b3ed.http_request,{url='http://example.test'}))
            b3ed.start_task({id='http'},function()
                assert(not pcall(function() string.gsub('x','x',function()
                    return b3ed.http_request({url='http://example.test'}) end) end))
                return true
            end,function(_,answer) assert(answer.ok and answer.value);b3ed.status('caught') end)
        end)
    )");
    const auto plan = plan_effects(vm.call("command"), "source"); REQUIRE(plan); REQUIRE(plan->tasks.size() == 1);
    const auto result = plan_effects(vm.call("task_step", json::Object{}, plan->tasks.front().token), "source"); REQUIRE(result); CHECK(result->status == "caught");
}

namespace {
struct Server {
    test::TempDir dir;
    std::mutex mutex;
    std::string output;
    std::string errors;
    std::optional<int> exit_code;
    json::Value endpoints;
    std::unique_ptr<platform::Process> process;
    Server() {
        const auto script = test::source_path("tools/e2e/http_server.py");
        REQUIRE_MESSAGE(std::filesystem::is_regular_file(script), fs::to_utf8(script));
        auto started = platform::Process::start({.argv = {"python3", fs::to_utf8(script), fs::to_utf8(dir.path())}},
            [this](std::string_view bytes) { const std::scoped_lock lock(mutex); output += bytes; },
            [this](std::string_view bytes) { const std::scoped_lock lock(mutex); errors += bytes; },
            [this](int code) { const std::scoped_lock lock(mutex); exit_code = code; });
        REQUIRE_MESSAGE(started, (started ? "" : started.error().message)); process = std::move(*started);
        const bool ready = wait_until([&] {
            const std::scoped_lock lock(mutex);
            return output.find('\n') != std::string::npos || exit_code.has_value();
        });
        const std::scoped_lock lock(mutex);
        REQUIRE_MESSAGE((ready && output.find('\n') != std::string::npos),
                        "HTTP fixture startup failed; exit=", exit_code.value_or(-1), "; stderr: ", errors);
        const auto parsed = json::parse(output); REQUIRE_MESSAGE(parsed, output); endpoints = *parsed;
    }
    std::string url(std::string_view path = "/", std::string_view kind = "http") const {
        const auto* value = endpoints.find(kind); REQUIRE(value); REQUIRE(value->as_string()); return *value->as_string() + std::string(path);
    }
};
json::Value fetch(const json::Value& options) {
    const auto request = parse_http_request(options); REQUIRE(request);
    const auto executable = fs::executable_path(); REQUIRE(executable);
    auto task = TaskHttp::start(*request, *executable, nullptr); REQUIRE(task);
    REQUIRE(wait_until([&] { return (*task)->ready(); }));
    const auto result = (*task)->take(); REQUIRE(valid_http_result(result, request->max_response_bytes)); return result;
}
struct Loader {
    test::TempDir dir;
    std::unique_ptr<Service> service;
    std::vector<Update> updates;
    Loader() {
        const auto root = dir.path() / "http"; std::filesystem::create_directory(root);
        std::ofstream(root / "plugin.json") << kManifest; std::ofstream(root / "main.lua") << kScript;
        service = std::make_unique<Service>(nullptr); reload();
    }
    bool wait(const std::function<bool(const Update&)>& predicate) {
        return wait_until([&] {
            auto ready = service->take(); bool found = false;
            for (auto& update : ready) { found = predicate(update) || found; updates.push_back(std::move(update)); } return found;
        });
    }
    void reload(std::vector<std::string> disabled = {}) { service->reload(dir.path(), std::move(disabled)); REQUIRE(wait([](const auto& update) { return update.catalog != nullptr; })); }
    void command(json::Value args, std::int64_t version = 0) { REQUIRE(service->command("http", "test", context(version), std::move(args))); }
    void run(json::Value request) { json::Object args; args.set("options", std::move(request)); command(std::move(args)); }
    void status(std::string_view expected) { REQUIRE(wait([&](const auto& update) {
        const auto plan = plan_effects(update.result, "source"); return plan && plan->status == expected;
    })); }
    void mode(std::string name) { json::Object args; args.set("mode", std::move(name)); command(std::move(args)); }
};
}
TEST_CASE("plugin HTTP: local requests preserve UTF-8, NUL, duplicate headers and HTTP error statuses") {
    Server server;
    const auto response = fetch(options(server.url())); REQUIRE(response.find("body")); CHECK(*response.find("body")->as_string() == "Привет é🙂\n");
    const auto* headers = response.find("headers"); REQUIRE(headers); REQUIRE(headers->as_array());
    std::size_t duplicates = 0; for (const auto& header : *headers->as_array()) if (*header.find("name")->as_string() == "X-Duplicate") ++duplicates;
    CHECK(duplicates == 2);
    auto post = options(server.url("/echo")); post.as_object()->set("method", "POST"); const std::string body("é\0🙂", 7); post.as_object()->set("body", body);
    const auto echo = fetch(post); CHECK(*echo.find("body")->as_string() == body);
    for (const auto& [path, expected] : {std::pair{"/redirect", 302}, {"/error", 503}, {"/empty", 204}}) {
        const auto value = fetch(options(server.url(path))); REQUIRE(value.find("status")); CHECK(value.find("status")->as_integer() == expected);
    }
    auto head = options(server.url()); head.as_object()->set("method", "HEAD"); const auto empty = fetch(head); CHECK(*empty.find("body")->as_string() == "");
}
TEST_CASE("plugin HTTP: limits and transport errors produce structured results") {
    Server server;
    for (const auto* path : {"/big", "/headerbig", "/manyheaders"}) { CAPTURE(path); CHECK(code(fetch(options(server.url(path)))) == "too_large"); }
    // libcurl может отвергнуть строку по своему пределу ещё до header callback.
    const auto huge = fetch(options(server.url("/headerhuge"))); CHECK(huge.find("ok")->as_bool() == false);
    CHECK(code(fetch(options(server.url("/bad")))) == "invalid_utf8");
    CHECK(code(fetch(options(server.url("/drop")))) == "io");
    CHECK(code(fetch(options(server.url("/", "refused")))) == "connect");
    CHECK(code(fetch(options(server.url("/slowbody"), 100))) == "timeout");
    auto zero = options(server.url()); zero.as_object()->set("max_response_bytes", 0); CHECK(code(fetch(zero)) == "too_large");
    auto escaped = options(server.url("/escaped")); escaped.as_object()->set("max_response_bytes", 524288);
    const auto result = fetch(escaped); REQUIRE(result.find("body")); CHECK(result.find("body")->as_string()->size() == 500000);
}
TEST_CASE("plugin HTTP: HTTPS verifies the peer and uses platform trust") {
#ifdef _WIN32
    // Wine 10 не выполняет автоматическую проверку Schannel как настоящая Windows.
    if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) {
        MESSAGE("Schannel trust validation requires native Windows; skipped under Wine");
        return;
    }
#endif
    Server server;
    const auto untrusted = fetch(options(server.url("/", "https")));
    INFO(json::write(untrusted)); CHECK(code(untrusted) == "tls");
#ifndef _WIN32
    const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto input = json::write(options(server.url("/", "https")), {.indent = 0}) + '\n';
    const auto result = platform::run_owned_process({.argv = {fs::to_utf8(*executable), "--plugin-http"},
        .env = {{"SSL_CERT_FILE", fs::to_utf8(server.dir.path() / "certificate.pem")}}}, input, std::chrono::steady_clock::now() + 5s, 1048576);
    REQUIRE(result); INFO(result->out); INFO(result->err); REQUIRE(result->exit_code == 0);
    const auto value = json::parse(result->out); REQUIRE(value); CHECK(value->find("ok")->as_bool() == true);
#endif
}
TEST_CASE("plugin HTTP: completion before the deadline survives late delivery") {
    Server server; const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto request = parse_http_request(options(server.url(), 1000)); REQUIRE(request);
    std::atomic<bool> finished{false}; auto task = TaskHttp::start(*request, *executable, [&] { finished = true; }); REQUIRE(task);
    REQUIRE(wait_until([&] { return finished.load(); })); std::this_thread::sleep_for(1100ms);
    CHECK((*task)->take().find("ok")->as_bool() == true);
}
TEST_CASE("plugin HTTP: cancelled workers retain capacity until native cleanup finishes") {
    struct Gate {
        std::mutex mutex;
        std::condition_variable condition;
        bool released = false;
        std::atomic<int> entered{0};
        void wait() { ++entered; std::unique_lock lock(mutex); condition.wait(lock, [&] { return released; }); }
        void open() { const std::scoped_lock lock(mutex); released = true; condition.notify_all(); }
    };
    const auto gate = std::make_shared<Gate>();
    // NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): локальная защита fixture при REQUIRE.
    struct Release { std::shared_ptr<Gate> gate; ~Release() { gate->open(); } } release{gate};
    const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto request = parse_http_request(options("http://example.test/")); REQUIRE(request);
    auto wakes = std::make_shared<std::atomic<int>>(0);
    std::vector<std::shared_ptr<TaskHttp>> tasks;
    REQUIRE(wait_until([&] {
        while (tasks.size() < TaskHttp::kLimit) {
            auto task = TaskHttp::start(*request, *executable, [wakes] { ++*wakes; }, [gate] { gate->wait(); return false; });
            if (!task) return false;
            tasks.push_back(std::move(*task));
        }
        return true;
    }));
    REQUIRE(wait_until([&] { return gate->entered.load() == static_cast<int>(TaskHttp::kLimit); }));
    CHECK_FALSE(TaskHttp::start(*request, *executable, nullptr));
    const auto before = std::chrono::steady_clock::now(); tasks.clear(); CHECK(std::chrono::steady_clock::now() - before < 1s);
    CHECK_FALSE(TaskHttp::start(*request, *executable, nullptr));
    gate->open(); REQUIRE(wait_until([&] { return wakes->load() == static_cast<int>(TaskHttp::kLimit); }));
}
TEST_CASE("plugin HTTP: slow requests free the same host and sibling plugins beyond the RPC watchdog") {
    Server server; Loader loader;
    const auto other = loader.dir.path() / "other"; std::filesystem::create_directory(other);
    auto manifest = json::parse(kManifest); REQUIRE(manifest); manifest->as_object()->set("id", "other");
    std::ofstream(other / "plugin.json") << json::write(*manifest);
    std::ofstream(other / "main.lua") << "b3ed.register_command('test',function() b3ed.status('sibling') end)";
    loader.reload(); loader.run(options(server.url("/slow")));
    REQUIRE(wait_until([&] { return std::filesystem::exists(server.dir.path() / "requests.jsonl"); }));
    loader.mode("probe"); loader.status("alive:1");
    REQUIRE(loader.service->command("other", "test", context(), json::Object{})); loader.status("sibling");
    loader.status("http:200:Привет é🙂\n"); for (const auto& update : loader.updates) CHECK_FALSE(update.stopped);
}
TEST_CASE("plugin HTTP: lifecycle cancellation closes owned connections without late callbacks") {
    Server server;
    for (const auto* mode : {"cancel", "all", "replace", "edit", "close", "reload", "disable", "crash", "shutdown"}) {
        CAPTURE(mode); Loader loader; const std::string marker(mode);
        loader.run(options(server.url("/hold/" + marker), 30000));
        REQUIRE(wait_until([&] { return std::filesystem::exists(server.dir.path() / (marker + ".started")); }));
        const std::string_view action(mode);
        if (action == "cancel" || action == "crash") loader.mode(marker);
        else if (action == "all") loader.service->cancel_tasks();
        else if (action == "replace") { loader.run(options(server.url("/empty"))); loader.status("http:204:"); }
        else if (action == "edit") loader.service->invalidate_document(1, 1);
        else if (action == "close") loader.service->invalidate_document(1);
        else if (action == "reload") loader.reload();
        else if (action == "disable") loader.reload({"http"});
        else loader.service.reset();
        REQUIRE(wait_until([&] { return std::filesystem::exists(server.dir.path() / (marker + ".closed")); }));
        for (const auto& update : loader.updates) { const auto plan = plan_effects(update.result, "source"); if (plan) CHECK(plan->status != "http:200:Привет é🙂\n"); }
    }
}
TEST_CASE("plugin HTTP: cancelling a TLS handshake closes the helper without joining it") {
    Server server; const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto request = parse_http_request(options(server.url("/", "tls_stall"), 30000)); REQUIRE(request);
    auto task = TaskHttp::start(*request, *executable, nullptr); REQUIRE(task);
    REQUIRE(wait_until([&] { return std::filesystem::exists(server.dir.path() / "tls.started"); }));
    const auto before = std::chrono::steady_clock::now(); task->reset(); CHECK(std::chrono::steady_clock::now() - before < 1s);
    REQUIRE(wait_until([&] { return std::filesystem::exists(server.dir.path() / "tls.closed"); }));
}
TEST_CASE("plugin HTTP: shipped HTTP Preview example fetches a resource into its owned panel") {
    Server server; Loader loader;
    std::filesystem::copy(test::source_path("examples/plugins/http_preview"), loader.dir.path() / "http_preview", std::filesystem::copy_options::recursive);
    loader.reload(); json::Object args; args.set("url", server.url("/error"));
    REQUIRE(loader.service->command("http_preview", "fetch", context(), std::move(args)));
    REQUIRE(loader.wait([](const auto& update) {
        const auto plan = plan_effects(update.result, "source");
        if (!plan || plan->panels.empty()) return false;
        CHECK(plan->panels.front().title == "HTTP Preview"); CHECK(plan->panels.front().text == "HTTP 503\n\nПривет é🙂\n"); return true;
    }));
}
#ifdef B3ED_HTTP_RESOLVER_SHIM
TEST_CASE("plugin HTTP: resolver errors and a blocked getaddrinfo remain isolated in the helper") {
    const test::TempDir dir; const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto helper = dir.path() / "helper";
    // Пути fixture не содержат одинарных кавычек; строка не включает пользовательские данные.
    { std::ofstream file(helper); file << "#!/bin/sh\nexport LD_PRELOAD='" B3ED_HTTP_RESOLVER_SHIM "'\n"
        "export ASAN_OPTIONS=verify_asan_link_order=0\nexport B3ED_HTTP_DNS_MARKER='" << fs::to_utf8(dir.path() / "dns.started")
        << "'\nexport B3ED_HTTP_CONNECT_MARKER='" << fs::to_utf8(dir.path() / "connect.started") << "'\nexec '" << fs::to_utf8(*executable) << "' \"$@\"\n"; }
    std::filesystem::permissions(helper, std::filesystem::perms::owner_all);
    auto request = parse_http_request(options("http://dns-failure.test/")); REQUIRE(request);
    auto task = TaskHttp::start(*request, helper, nullptr); REQUIRE(task); REQUIRE(wait_until([&] { return (*task)->ready(); })); CHECK(code((*task)->take()) == "dns"); task->reset();
    request = parse_http_request(options("http://dns-wait.test/", 30000)); REQUIRE(request);
    task = TaskHttp::start(*request, helper, nullptr); REQUIRE(task);
    REQUIRE(wait_until([&] { return std::filesystem::exists(dir.path() / "dns.started"); }));
    const auto before = std::chrono::steady_clock::now(); task->reset(); CHECK(std::chrono::steady_clock::now() - before < 1s);
    std::filesystem::remove(dir.path() / "dns.started");
    request = parse_http_request(options("http://dns-wait.test/", 500)); REQUIRE(request);
    task = TaskHttp::start(*request, helper, nullptr); REQUIRE(task);
    REQUIRE(wait_until([&] { return std::filesystem::exists(dir.path() / "dns.started"); }));
    REQUIRE(wait_until([&] { return (*task)->ready(); })); CHECK(code((*task)->take()) == "timeout");
    task->reset(); request = parse_http_request(options("http://127.0.0.1:1/", 30000)); REQUIRE(request);
    task = TaskHttp::start(*request, helper, nullptr); REQUIRE(task);
    REQUIRE(wait_until([&] { return std::filesystem::exists(dir.path() / "connect.started"); }));
    const auto connecting = std::chrono::steady_clock::now(); task->reset(); CHECK(std::chrono::steady_clock::now() - connecting < 1s);
}
#endif
