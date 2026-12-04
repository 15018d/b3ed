// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <sstream>
#include <thread>
#include "plugins/process_io.hpp"
#include "plugins/runtime.hpp"
#include "plugins/service.hpp"
#include "plugins/effects.hpp"
#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "tests/source_path.hpp"
#include "tests/process_state.hpp"

using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;

namespace {
json::Value options(const std::filesystem::path& cwd, std::vector<std::string> argv) {
#ifdef _WIN32
    // Python доступен и без Unix-утилит в PATH нативной Windows.
    if (argv.front() == "cat") argv = {"python3", "-c", "import sys;sys.stdout.buffer.write(sys.stdin.buffer.read())"};
    else if (argv.front() == "true") argv = {"python3", "-c", "pass"};
    else if (argv.front() == "sleep") argv = {"python3", "-c", "import sys,time;time.sleep(float(sys.argv[1]))", argv.at(1)};
    else if (argv.front() == "printf") argv = {"python3", "-c", "import sys;sys.stdout.write(sys.argv[1])", argv.at(1)};
    if (argv.front() == "python3") argv.insert(argv.begin() + 1, {"-X", "utf8"});
#endif
    json::Array args; for (auto& arg : argv) args.emplace_back(std::move(arg));
    json::Object value; value.set("argv", std::move(args)); value.set("cwd", fs::to_utf8(cwd)); return value;
}
bool wait_until(const std::function<bool()>& ready) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (ready()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return false;
}
std::string error_code(const json::Value& value) {
    const auto* error = value.find("error"); const auto* code = error ? error->find("code") : nullptr;
    return code && code->as_string() ? *code->as_string() : "";
}
constexpr auto kManifest = R"({"api_version":1,"id":"proc","name":"Process","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})";
constexpr auto kScript = R"(
local n=0
b3ed.register_command('test',function(ctx,args)
    if args.mode=='probe' then b3ed.status('alive:'..n);return end
    if args.mode=='cancel' then b3ed.cancel_task('process');return end
    b3ed.start_task({id='process'},function(original)
        n=n+1
        local result=b3ed.run_process(args.options)
        if args.twice then result=b3ed.run_process(args.options) end
        if args.sleep then b3ed.task_sleep(1) end
        if args.size and result.ok then
            assert(result.stdout==args.options.stdin and result.stderr=='')
            return {ok=true,size=#result.stdout+#result.stderr}
        end
        return result
    end,function(original,result)
        assert(result.ok,result.error)
        local value=result.value
        if value.ok and value.size then b3ed.status('size:'..value.size)
        elseif value.ok then b3ed.status('process:'..original.buffer..':'..value.exit_code..':'..value.stdout..':'..value.stderr)
        else b3ed.status('error:'..value.error.code) end
    end)
end)
)";
Context context(std::int64_t version = 0) {
    json::Object metadata; metadata.set("buffer", 1); metadata.set("version", version);
    metadata.set("text", "source"); metadata.set("path", "document.txt"); metadata.set("closed", false);
    Context result; result.metadata = std::move(metadata); return result;
}
std::string status(const Update& update) {
    const auto result = plan_effects(update.result, "source"); return result ? result->status : "";
}
struct VM {
    test::TempDir dir;
    std::unique_ptr<Runtime> runtime;
    explicit VM(std::string_view script = kScript) {
        { std::ofstream(dir.path() / "main.lua") << script; }
        auto manifest = parse_manifest(kManifest); REQUIRE(manifest); manifest->root = dir.path();
        runtime = std::make_unique<Runtime>(std::move(*manifest)); REQUIRE(call("activate").find("ok")->as_bool() == true);
    }
    json::Value call(std::string method, json::Value args = json::Object{}, std::int64_t token = 0, const json::Value* result = nullptr) {
        json::Object request; request.set("method", std::move(method)); request.set("name", "test"); request.set("args", std::move(args));
        request.set("context", context().metadata); request.set("token", token); if (result) request.set("io_result", *result);
        return runtime->call(request);
    }
    std::int64_t start(json::Value args) {
        const auto result = plan_effects(call("command", std::move(args)), "source"); REQUIRE(result); REQUIRE(result->tasks.size() == 1);
        return result->tasks.front().token;
    }
};
struct Loader {
    test::TempDir dir;
    std::unique_ptr<Service> service;
    std::vector<Update> updates;
    Loader() {
        const auto root = dir.path() / "proc"; std::filesystem::create_directory(root);
        { std::ofstream(root / "plugin.json") << kManifest; std::ofstream(root / "main.lua") << kScript; }
        service = std::make_unique<Service>(nullptr); reload();
    }
    bool wait(const std::function<bool(const Update&)>& predicate) {
        return wait_until([&] {
            auto ready = service->take(); bool found = false;
            for (auto& update : ready) { found = predicate(update) || found; updates.push_back(std::move(update)); }
            return found;
        });
    }
    void reload(std::vector<std::string> disabled = {}) {
        service->reload(dir.path(), std::move(disabled)); REQUIRE(wait([](const auto& update) { return update.catalog != nullptr; }));
    }
    void wait_status(std::string_view expected) {
        CAPTURE(std::string(expected)); const bool found = wait([&](const auto& update) { return status(update) == expected; });
        std::string trace; if (!found) for (const auto& update : updates) trace += json::write(update.result, {.indent = 0}).substr(0, 2048) + '\n';
        REQUIRE_MESSAGE(found, trace);
    }
    void run(json::Value request, std::int64_t version = 0, bool size = false) {
        json::Object args; args.set("options", std::move(request)); args.set("size", size);
        REQUIRE(service->command("proc", "test", context(version), std::move(args)));
    }
    void probe(std::string_view expected, std::int64_t version = 0) {
        json::Object args; args.set("mode", "probe"); REQUIRE(service->command("proc", "test", context(version), std::move(args))); wait_status(expected);
    }
};
struct Gate {
    std::mutex mutex;
    std::condition_variable condition;
    bool open = false;
    std::atomic<int> entered{0};
    void wait() { ++entered; std::unique_lock lock(mutex); condition.wait(lock, [&] { return open; }); }
    void release() { const std::scoped_lock lock(mutex); open = true; condition.notify_all(); }
};
struct ReleaseGate {
    std::shared_ptr<Gate> gate;
    ~ReleaseGate() { gate->release(); }
};
}

TEST_CASE("plugin process IO: pure validation requires argv, absolute cwd and bounded environment") {
    test::TempDir dir;
    auto value = options(dir.path(), {"program", "", "a b;$HOME"});
    const auto parsed = parse_process_request(value); REQUIRE(parsed);
    CHECK(parsed->max_output_bytes == 262144); CHECK(parsed->timeout == 5s);
    CHECK(parse_process_request(process_request_value(*parsed)));
    for (const auto* raw : {R"({})", R"({"argv":"program","cwd":"/tmp"})", R"({"argv":[],"cwd":"/tmp"})",
        R"({"argv":[""],"cwd":"/tmp"})", R"({"argv":["x\u0000y"],"cwd":"/tmp"})", R"({"argv":["p"],"cwd":"relative"})",
        R"({"argv":["p"],"cwd":"/tmp","env":{"X":1}})", R"({"argv":["p"],"cwd":"/tmp","env":{"A=B":"x"}})",
        R"({"argv":["p"],"cwd":"/tmp","stdin":false})",
        R"({"argv":["p"],"cwd":"/tmp","timeout_ms":0})", R"({"argv":["p"],"cwd":"/tmp","max_output_bytes":1048577})",
        R"({"argv":["p"],"cwd":"/tmp","shell":true})"}) {
        const auto options = json::parse(raw); REQUIRE(options); CHECK_FALSE(parse_process_request(*options));
    }
    value.as_object()->set("stdin", std::string("a\0b", 3)); CHECK(parse_process_request(value));
    value.as_object()->set("stdin", std::string(kMaxReadBytes, 'x')); CHECK_FALSE(parse_process_request(value));
    value = options(dir.path(), {"program", std::string(1, '\xff')}); CHECK_FALSE(parse_process_request(value));
    CHECK(valid_process_result(process_error("io", "error"), 0));
    CHECK_FALSE(valid_process_result(json::Object{}, 0));
}

TEST_CASE("plugin process IO: coroutine validation preserves suspended work and permits repeated processes") {
    VM vm;
    json::Object args; auto request = options(vm.dir.path(), {"program"}); request.as_object()->set("max_output_bytes", 8);
    args.set("options", request); args.set("twice", true); args.set("sleep", true);
    const auto token = vm.start(args);
    auto waiting = vm.call("task_step", json::Object{}, token); REQUIRE(waiting.find("task_run_process")); CHECK(parse_task_wait(waiting));
    CHECK(vm.call("task_step", json::Object{}, token).find("ok")->as_bool() == false);
    const auto invalid = json::parse(R"({"ok":true,"exit_code":0,"stdout":"123456789","stderr":""})"); REQUIRE(invalid);
    CHECK(vm.call("task_step", json::Object{}, token, &*invalid).find("ok")->as_bool() == false);
    const auto response = json::parse(R"({"ok":true,"exit_code":7,"stdout":"é","stderr":"err"})"); REQUIRE(response);
    CHECK(valid_process_result(*response, 5)); CHECK_FALSE(valid_process_result(*response, 4));
    waiting = vm.call("task_step", json::Object{}, token, &*response); REQUIRE(waiting.find("task_run_process"));
    waiting = vm.call("task_step", json::Object{}, token, &*response); REQUIRE(parse_task_wait(waiting)); CHECK(*parse_task_wait(waiting) == 1ms);
    const auto done = plan_effects(vm.call("task_step", json::Object{}, token), "source"); REQUIRE(done);
    CHECK(done->status == "process:1:7:é:err");
    CHECK(vm.call("task_step", json::Object{}, token, &*response).find("ok")->as_bool() == false);
}

TEST_CASE("plugin process IO: context errors are catchable and all IO continuations are exclusive") {
    VM vm(R"(
        assert(io==nil and os==nil and package==nil)
        assert(not pcall(b3ed.run_process,{argv={'p'},cwd='/tmp'}))
        b3ed.register_command('test',function()
            assert(not pcall(b3ed.run_process,{argv={'p'},cwd='/tmp'}))
            b3ed.start_task({id='process'},function()
                assert(not pcall(b3ed.run_process,{argv='p',cwd='/tmp'}))
                assert(not pcall(function() string.gsub('x','x',function()
                    b3ed.run_process({argv={'p'},cwd='/tmp'});return 'x'
                end) end));return true
            end,function(original,result) assert(result.ok);b3ed.status('caught') end)
        end)
    )");
    const auto token = vm.start(json::Object{});
    const auto result = plan_effects(vm.call("task_step", json::Object{}, token), "source"); REQUIRE(result); CHECK(result->status == "caught");
    for (const auto* other : {"task_read_file", "task_write_file", "task_wait_ms"}) {
        json::Object value; value.set("ok", true); value.set("task_pending", true); value.set("effects", json::Array{});
        value.set("task_run_process", json::Object{}); CHECK(parse_task_wait(value));
        value.set(other, 1); CHECK_FALSE(parse_task_wait(value));
    }
}

TEST_CASE("plugin process IO: cancelled operations retain quota until native cleanup completes") {
    test::TempDir dir;
    const auto request = parse_process_request(options(dir.path(), {"unused-program"})); REQUIRE(request);
    auto gate = std::make_shared<Gate>(); ReleaseGate release{gate};
    auto wakes = std::make_shared<std::atomic<int>>(0);
    std::vector<std::shared_ptr<TaskProcess>> tasks;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (tasks.size() < TaskProcess::kLimit && std::chrono::steady_clock::now() < deadline) {
        auto task = TaskProcess::start(*request, [wakes] { ++*wakes; }, [gate] { gate->wait(); return false; });
        if (task) tasks.push_back(std::move(*task)); else std::this_thread::sleep_for(5ms);
    }
    REQUIRE(tasks.size() == TaskProcess::kLimit); REQUIRE(wait_until([&] { return gate->entered.load() == static_cast<int>(TaskProcess::kLimit); }));
    CHECK_FALSE(TaskProcess::start(*request, nullptr));
    const auto before = std::chrono::steady_clock::now(); tasks.clear(); CHECK(std::chrono::steady_clock::now() - before < 1s);
    CHECK_FALSE(TaskProcess::start(*request, nullptr));
    gate->release(); REQUIRE(wait_until([&] { return wakes->load() == static_cast<int>(TaskProcess::kLimit); }));
    auto task = TaskProcess::start(*request, nullptr); REQUIRE(task);
    REQUIRE(wait_until([&] { return (*task)->ready(); })); CHECK(error_code((*task)->take()) == "not_found");
}

namespace {

std::vector<int> marker_pids(const std::filesystem::path& path) {
    std::ifstream marker(path); int first = 0; int second = 0; marker >> first >> second;
    return first > 0 && second > 0 ? std::vector<int>{first, second} : std::vector<int>{};
}
json::Value blocked_options(const std::filesystem::path& cwd) {
    auto value = options(cwd, {"python3", "-c",
        "import os,subprocess,sys,time;p=subprocess.Popen([sys.executable,'-c','import time;time.sleep(30)']);open(sys.argv[1],'w').write(str(os.getpid())+' '+str(p.pid));time.sleep(30)", fs::to_utf8(cwd / "pids")});
    value.as_object()->set("timeout_ms", 30000); return value;
}
}

TEST_CASE("plugin process IO: service preserves UTF-8, environment, stdin and nonzero exit") {
    Loader loader;
#ifdef _WIN32
    auto request = options(loader.dir.path(), {"python3", "-c",
        "import os,sys;sys.stdout.write(sys.stdin.read()+os.environ['B3ED_VALUE']+'|'+os.environ['B3ED_SECOND']+'|'+sys.argv[1]);sys.stderr.write('err');sys.exit(3)", "$HOME;literal"});
    json::Object env; env.set("B3ED_VALUE", "é🙂"); env.set("B3ED_SECOND", "lower"); request.as_object()->set("env", std::move(env)); request.as_object()->set("stdin", "input:");
#else
    auto request = options(loader.dir.path(), {"python3", "-c",
        "import os,sys;sys.stdout.write(sys.stdin.read()+os.environ['B3ED_VALUE']+'|'+os.environ['b3ed_value']+'|'+sys.argv[1]);sys.stderr.write('err');sys.exit(3)", "$HOME;literal"});
    json::Object env; env.set("B3ED_VALUE", "é🙂"); env.set("b3ed_value", "lower"); request.as_object()->set("env", std::move(env)); request.as_object()->set("stdin", "input:");
#endif
    loader.run(request); loader.wait_status("process:1:3:input:é🙂|lower|$HOME;literal:err"); loader.probe("alive:1");
    for (const auto& update : loader.updates) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin process IO: missing programs, timeout, output overflow and invalid UTF-8 leave the host usable") {
    Loader loader;
    loader.run(options(loader.dir.path(), {"b3ed-no-such-program"})); loader.wait_status("error:not_found");
    loader.run(options(loader.dir.path() / "missing-directory", {"true"})); loader.wait_status("error:io");
    auto timeout = options(loader.dir.path(), {"sleep", "30"}); timeout.as_object()->set("timeout_ms", 100);
    loader.run(timeout); loader.wait_status("error:timeout");
    auto overflow = options(loader.dir.path(), {"python3", "-c", "import sys;sys.stdout.write('x'*65536)"}); overflow.as_object()->set("max_output_bytes", 100);
    loader.run(overflow); loader.wait_status("error:too_large");
    loader.run(options(loader.dir.path(), {"python3", "-c", "import sys;sys.stderr.buffer.write(b'\\xff')"})); loader.wait_status("error:invalid_utf8");
    loader.probe("alive:5");
    loader.run(options(loader.dir.path(), {"printf", "again"})); loader.wait_status("process:1:0:again:");
    for (const auto& update : loader.updates) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin process IO: full escaped input and output survive the host protocol") {
    Loader loader;
    const std::string input(1048000, '\0');
    auto request = options(loader.dir.path(), {"cat"}); request.as_object()->set("stdin", input); request.as_object()->set("max_output_bytes", 1048576);
    loader.run(request, 0, true); loader.wait_status("size:1048000");
    loader.probe("alive:1");
}

TEST_CASE("plugin process IO: a waiting process frees its host and other plugins") {
    Loader loader;
    const auto other = loader.dir.path() / "other"; std::filesystem::create_directory(other);
    auto manifest = json::parse(kManifest); REQUIRE(manifest); manifest->as_object()->set("id", "other");
    { std::ofstream(other / "plugin.json") << json::write(*manifest);
      std::ofstream(other / "main.lua") << "b3ed.register_command('test',function() b3ed.status('other_alive') end)"; }
    loader.reload(); loader.run(blocked_options(loader.dir.path()));
    REQUIRE(wait_until([&] { return marker_pids(loader.dir.path() / "pids").size() == 2; }));
    const auto pids = marker_pids(loader.dir.path() / "pids");
    loader.probe("alive:1"); REQUIRE(loader.service->command("other", "test", context(), json::Object{})); loader.wait_status("other_alive");
    loader.service->cancel_tasks();
    REQUIRE(wait_until([&] { return std::ranges::none_of(pids, test::process_running); }));
}

TEST_CASE("plugin process IO: lifecycle cancellation kills descendants and discards stale completion") {
    for (const auto* mode : {"cancel", "all", "replace", "edit", "close", "reload", "disable", "shutdown"}) {
        INFO(std::string(mode)); Loader loader;
        loader.run(blocked_options(loader.dir.path()));
        REQUIRE(wait_until([&] { return marker_pids(loader.dir.path() / "pids").size() == 2; }));
        const auto pids = marker_pids(loader.dir.path() / "pids");
        const std::string_view action(mode); std::int64_t version = 0;
        if (action == "cancel") { json::Object args; args.set("mode", "cancel"); REQUIRE(loader.service->command("proc", "test", context(), std::move(args))); }
        else if (action == "all") loader.service->cancel_tasks();
        else if (action == "replace") { loader.run(options(loader.dir.path(), {"printf", "new"})); loader.wait_status("process:1:0:new:"); }
        else if (action == "edit") { loader.service->invalidate_document(1, 1); version = 1; }
        else if (action == "close") loader.service->invalidate_document(1);
        else if (action == "reload") loader.reload();
        else if (action == "disable") loader.reload({"proc"});
        else {
            const auto before = std::chrono::steady_clock::now(); loader.service.reset();
            CHECK(std::chrono::steady_clock::now() - before < 1s);
        }
        REQUIRE(wait_until([&] { return std::ranges::none_of(pids, test::process_running); }));
        if (action == "disable") loader.reload();
        if (loader.service) {
            std::string expected = "alive:1";
            if (action == "reload" || action == "disable") expected = "alive:0";
            else if (action == "replace") expected = "alive:2";
            loader.probe(expected, version);
            for (const auto& update : loader.updates) { CHECK_FALSE(update.stopped); CHECK(status(update) != "process:1:0::"); }
        }
    }
}

TEST_CASE("plugin process IO: shipped Process Report example runs its configured program on a snapshot") {
    Loader loader;
    std::filesystem::copy(test::source_path("examples/plugins/process_report"), loader.dir.path() / "process_report", std::filesystem::copy_options::recursive);
    loader.reload();
    auto original = context(); original.metadata.as_object()->set("path", fs::to_utf8(loader.dir.path() / "source.txt"));
#ifdef _WIN32
    json::Object settings;
    settings.set("argv", json::Array{"python3", "-X", "utf8", "-c",
        "import sys;data=sys.stdin.buffer.read();print(data.count(b'\\n'),len(data.split()),len(data))"});
    json::Object plugins; plugins.set("process_report", std::move(settings));
    original.settings[0] = std::move(plugins);
#endif
    REQUIRE(loader.service->command("process_report", "run", std::move(original), json::Object{}));
    std::string output;
    const bool completed = loader.wait([&](const auto& update) {
        const auto result = plan_effects(update.result, "source");
        if (!result || result->panels.empty()) return false;
        CHECK(result->panels.front().title == "Process Report"); output = result->panels.front().text; return true;
    });
    std::string trace;
    if (!completed) for (const auto& update : loader.updates) trace += json::write(update.result) + '\n';
    REQUIRE_MESSAGE(completed, trace);
    CHECK(output.starts_with("Exit code: 0\n"));
    CHECK(output.find('\r') == std::string::npos);
    const auto start = output.find("stdout:\n"); REQUIRE(start != std::string::npos);
    std::istringstream counts(output.substr(start + 8)); int lines = 0; int words = 0; int bytes = 0;
    counts >> lines >> words >> bytes; CHECK(lines == 0); CHECK(words == 1); CHECK(bytes == 6);
}
