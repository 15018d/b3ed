// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <thread>
#include "platform/fs.hpp"
#include "plugins/effects.hpp"
#include "plugins/file_io.hpp"
#include "plugins/file_write.hpp"
#include "plugins/runtime.hpp"
#include "plugins/service.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;

namespace {
json::Value options(const std::filesystem::path& path, std::size_t limit = kMaxReadBytes, int timeout = 5000) {
    json::Object value; value.set("path", fs::to_utf8(path)); value.set("max_bytes", static_cast<std::int64_t>(limit));
    value.set("timeout_ms", timeout); return value;
}
std::string error_code(const json::Value& value) {
    const auto* error = value.find("error");
    const auto* code = error ? error->find("code") : nullptr;
    return code && code->as_string() ? *code->as_string() : "";
}
std::string text_value(const json::Value& value) {
    const auto* text = value.find("text"); return text && text->as_string() ? *text->as_string() : "";
}
bool wait_until(const std::function<bool()>& ready, std::chrono::milliseconds timeout = 5s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (ready()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return false;
}
constexpr auto kManifest = R"({"api_version":1,"id":"files","name":"Files","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})";
constexpr auto kScript = R"(
local n=0
b3ed.register_command('test',function(ctx,args)
    if args.mode=='probe' then b3ed.status('probe:'..n);return end
    if args.mode=='cancel' then b3ed.cancel_task('read');return end
    b3ed.start_task({id='read'},function(original)
        n=n+1
        if args.delay then b3ed.task_sleep(1000) end
        local result
        if args.write=='create' then result=b3ed.create_text_file(args.options)
        elseif args.write=='replace' then result=b3ed.replace_text_file(args.options)
        else result=b3ed.read_text_file(args.options) end
        if args.twice then result=b3ed.read_text_file(args.options) end
        if args.sleep then b3ed.task_sleep(1) end
        return result
    end,function(original,result)
        assert(result.ok)
        if result.value.ok and result.value.publication then b3ed.status('write:'..result.value.publication)
        elseif result.value.ok then b3ed.status('read:'..original.buffer..':'..result.value.text)
        else b3ed.status('io_error:'..result.value.error.code) end
    end)
end)
)";
Context context(std::int64_t version = 0) {
    json::Object value; value.set("buffer", 1); value.set("version", version); value.set("text", "snapshot");
    value.set("path", "document.txt"); value.set("closed", false);
    Context result; result.metadata = std::move(value); return result;
}
struct VM {
    test::TempDir dir;
    std::unique_ptr<Runtime> runtime;
    explicit VM(std::string_view script = kScript) {
        std::ofstream(dir.path() / "main.lua") << script;
        auto manifest = parse_manifest(kManifest); REQUIRE(manifest); manifest->root = dir.path();
        runtime = std::make_unique<Runtime>(std::move(*manifest));
        REQUIRE(call("activate").find("ok")->as_bool() == true);
    }
    json::Value call(std::string method, json::Value args = json::Object{}, std::int64_t token = 0,
                      const json::Value* io_result = nullptr) {
        json::Object request; request.set("method", std::move(method)); request.set("name", "test"); request.set("context", context().metadata);
        request.set("args", std::move(args)); request.set("token", token);
        if (io_result) request.set("io_result", *io_result);
        return runtime->call(request);
    }
    std::int64_t start(json::Value args) {
        const auto result = plan_effects(call("command", std::move(args)), "snapshot"); REQUIRE(result); REQUIRE(result->tasks.size() == 1);
        return result->tasks.front().token;
    }
};
std::string status(const Update& update) {
    const auto effect = plan_effects(update.result, "snapshot"); return effect ? effect->status : "";
}
struct Loader {
    test::TempDir dir;
    std::unique_ptr<Service> service;
    std::vector<Update> updates;
    explicit Loader(std::filesystem::path executable = {}) {
        const auto plugin = dir.path() / "files"; std::filesystem::create_directories(plugin);
        std::ofstream(plugin / "plugin.json") << kManifest; std::ofstream(plugin / "main.lua") << kScript;
        service = std::make_unique<Service>(nullptr, std::move(executable));
        reload();
    }
    void reload() {
        service->reload(dir.path(), {});
        REQUIRE(wait([&](const auto& update) { return update.catalog != nullptr; }));
    }
    bool wait(const std::function<bool(const Update&)>& predicate) {
        return wait_until([&] {
            auto ready = service->take(); bool found = false;
            for (auto& update : ready) { found = predicate(update) || found; updates.push_back(std::move(update)); }
            return found;
        });
    }
    void wait_status(std::string_view expected) {
        CAPTURE(std::string(expected));
        const bool found = wait([&](const auto& update) { return status(update) == expected; });
        std::string trace;
        if (!found) for (const auto& update : updates) trace += json::write(update.result, {.indent = 0}).substr(0, 2048) + '\n';
        REQUIRE_MESSAGE(found, trace);
    }
    void read(const std::filesystem::path& path, int timeout = 5000, std::int64_t version = 0) {
        json::Object args; args.set("options", options(path, kMaxReadBytes, timeout));
        REQUIRE(service->command("files", "test", context(version), std::move(args)));
    }
    void probe(std::string_view expected = "probe:1", std::int64_t version = 0) {
        json::Object args; args.set("mode", "probe");
        REQUIRE(service->command("files", "test", context(version), std::move(args))); wait_status(expected);
    }
};
#ifndef _WIN32
std::string shell_quote(std::string_view text) {
    std::string result = "'";
    for (const char c : text) { if (c == '\'') result += "'\\''"; else result += c; }
    return result + "'";
}
std::filesystem::path fake_reader(test::TempDir& dir) {
    const auto exe = fs::executable_path(); REQUIRE(exe);
    const auto path = dir.path() / "reader";
    std::ofstream script(path);
    script << "#!/bin/sh\nif [ \"$1\" = --plugin-read-text ]; then\n"
              "case \"$2\" in\n"
              "*/slow) : > \"$2.started\"; exec sleep 30;;\n"
              "*/late) sleep 0.2; printf '%s\\n' '{\"ok\":true,\"text\":\"late\"}'; exit;;\n"
              "*/bad) printf 'invalid'; exit;;\n"
              "*/exit) exit 17;;\n"
              "*/overflow) exec head -c 9000000 /dev/zero;;\n"
              "esac\nfi\nexec " << shell_quote(fs::to_utf8(*exe)) << " \"$@\"\n";
    script.close();
    std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    return path;
}
#else
std::filesystem::path fake_reader(test::TempDir& dir) {
    const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto copy = dir.path() / "b3ed-test-reader.exe";
    std::filesystem::copy_file(*executable, copy);
    return copy;
}
#endif

namespace {
json::Value write_options(const std::filesystem::path& path, std::string text, std::optional<std::string> expected = std::nullopt) {
    json::Object value; value.set("path", fs::to_utf8(path)); value.set("text", std::move(text));
    if (expected) value.set("expected_text", std::move(*expected));
    return value;
}
struct WriteGate {
    std::mutex mutex;
    std::condition_variable condition;
    bool released = false;
    std::atomic<int> entered{0};
    void wait() {
        ++entered;
        std::unique_lock lock(mutex); condition.wait(lock, [&] { return released; });
    }
    void open() { const std::scoped_lock lock(mutex); released = true; condition.notify_all(); }
};
struct ReleaseWriteGate {
    std::shared_ptr<WriteGate> gate;
    ~ReleaseWriteGate() { gate->open(); }
};
}

TEST_CASE("plugin file IO: write requests require explicit mode, UTF-8 and bounded payloads") {
    test::TempDir dir;
    const auto path = dir.path() / "file";
    const auto create = parse_write_request(write_options(path, "é🙂\r\n"), false); REQUIRE(create);
    CHECK_FALSE(create->expected_text); CHECK(parse_write_operation(write_operation_value(*create)));
    CHECK_FALSE(parse_write_request(write_options(path, "new"), true));
    CHECK_FALSE(parse_write_request(write_options(path, "new", "old"), false));
    CHECK_FALSE(parse_write_request(write_options(path, std::string(1, '\xff')), false));
    CHECK_FALSE(parse_write_request(write_options(path, "new", std::string(1, '\xff')), true));
    CHECK_FALSE(parse_write_request(write_options(path, std::string(kMaxReadBytes, 'x'), "x"), true));
    auto unknown = write_options(path, "new"); unknown.as_object()->set("overwrite", true);
    CHECK_FALSE(parse_write_request(unknown, false));
    unknown = write_options(path, "new"); unknown.as_object()->set("timeout_ms", 0);
    CHECK_FALSE(parse_write_request(unknown, false));
    CHECK_FALSE(parse_write_operation(json::Object{}));
    auto descriptor = write_operation_value(*create); descriptor.as_object()->set("replace", true);
    CHECK_FALSE(parse_write_operation(descriptor));
    CHECK_FALSE(valid_write_result(json::Object{}));
    CHECK(valid_write_result(write_error("io", "error")));
    CHECK(valid_write_result(write_error("timeout", "error", "unknown")));
    CHECK_FALSE(valid_write_result(write_error("io", "error", "invalid")));
}

TEST_CASE("plugin file IO: write continuations reject malformed replies and can chain reads and writes") {
    VM vm(R"(b3ed.register_command('test',function(ctx,args)
        b3ed.start_task({id='write'},function()
            local created=b3ed.create_text_file({path=args.path,text='old'})
            assert(created.ok and created.publication=='complete')
            local replaced=b3ed.replace_text_file({path=args.path,text='new',expected_text='old'})
            assert(replaced.ok)
            local read=b3ed.read_text_file({path=args.path})
            assert(read.ok and read.text=='new');b3ed.task_sleep(1);return true
        end,function(original,result) assert(result.ok);b3ed.status('written') end)
    end))");
    json::Object args; args.set("path", fs::to_utf8(vm.dir.path() / "file"));
    const auto token = vm.start(args);
    auto waiting = vm.call("task_step", json::Object{}, token);
    REQUIRE(waiting.find("task_write_file")); CHECK(parse_write_operation(*waiting.find("task_write_file")));
    CHECK_FALSE(vm.call("task_step", json::Object{}, token).find("ok")->as_bool().value_or(true));
    const auto bad = read_error("io", "missing publication");
    CHECK_FALSE(vm.call("task_step", json::Object{}, token, &bad).find("ok")->as_bool().value_or(true));
    const auto reply = json::parse(R"({"ok":true,"publication":"complete"})"); REQUIRE(reply);
    waiting = vm.call("task_step", json::Object{}, token, &*reply); REQUIRE(waiting.find("task_write_file"));
    CHECK(parse_write_operation(*waiting.find("task_write_file"))->expected_text == "old");
    waiting = vm.call("task_step", json::Object{}, token, &*reply); REQUIRE(waiting.find("task_read_file"));
    const auto text = json::parse(R"({"ok":true,"text":"new"})"); REQUIRE(text);
    waiting = vm.call("task_step", json::Object{}, token, &*text); CHECK(*parse_task_wait(waiting) == 1ms);
    const auto done = plan_effects(vm.call("task_step", json::Object{}, token), "snapshot"); REQUIRE(done);
    CHECK(done->status == "written");
    CHECK_FALSE(vm.call("task_step", json::Object{}, token, &*reply).find("ok")->as_bool().value_or(true));
}

TEST_CASE("plugin file IO: writes reject invocation context, invalid arguments and non-yieldable calls") {
    VM vm(R"(
        assert(not pcall(b3ed.create_text_file,{path='/tmp/file',text='x'}))
        b3ed.register_command('test',function()
            assert(not pcall(b3ed.replace_text_file,{path='/tmp/file',text='x',expected_text='y'}))
            b3ed.start_task({id='write'},function()
                assert(not pcall(b3ed.create_text_file,{path='relative',text='x'}))
                assert(not pcall(b3ed.replace_text_file,{path='/tmp/file',text='x'}))
                assert(not pcall(function() string.gsub('x','x',function()
                    b3ed.create_text_file({path='/tmp/file',text='x'});return 'x'
                end) end))
                return true
            end,function(original,result) assert(result.ok);b3ed.status('caught') end)
        end)
    )");
    const auto token = vm.start(json::Object{});
    const auto done = plan_effects(vm.call("task_step", json::Object{}, token), "snapshot"); REQUIRE(done);
    CHECK(done->status == "caught");
}

TEST_CASE("plugin file IO: continuations cannot combine writes, reads and timers") {
    json::Object value; value.set("ok", true); value.set("task_pending", true); value.set("effects", json::Array{});
    value.set("task_write_file", json::Object{}); CHECK(parse_task_wait(value));
    value.set("task_wait_ms", 1); CHECK_FALSE(parse_task_wait(value));
    value.erase("task_wait_ms"); value.set("task_read_file", json::Object{}); CHECK_FALSE(parse_task_wait(value));
}

TEST_CASE("plugin file IO: service creates and replaces external files while errors preserve its VM") {
    Loader loader;
    const auto path = loader.dir.path() / "written é.txt";
    const auto submit = [&](bool replace, std::string text, std::optional<std::string> expected = std::nullopt) {
        json::Object args; args.set("write", replace ? "replace" : "create"); args.set("options", write_options(path, std::move(text), std::move(expected)));
        REQUIRE(loader.service->command("files", "test", context(), std::move(args)));
    };
    submit(false, "old é🙂"); loader.wait_status("write:complete"); CHECK(*fs::read_file(path) == "old é🙂");
    submit(false, "wrong"); loader.wait_status("io_error:exists"); CHECK(*fs::read_file(path) == "old é🙂");
    submit(true, "wrong", "stale"); loader.wait_status("io_error:conflict"); CHECK(*fs::read_file(path) == "old é🙂");
    submit(true, "new\r\n", "old é🙂"); loader.wait_status("write:complete"); CHECK(*fs::read_file(path) == "new\r\n");
    loader.probe("probe:4");
    for (const auto& update : loader.updates) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin file IO: delayed writes are cancelled by task and document lifecycle without side effects") {
    for (const auto* mode : {"cancel", "all", "edit", "close", "reload", "shutdown"}) {
        INFO(std::string(mode));
        Loader loader;
        const auto path = loader.dir.path() / "output";
        json::Object args; args.set("write", "create"); args.set("delay", true); args.set("options", write_options(path, "stale"));
        REQUIRE(loader.service->command("files", "test", context(), std::move(args)));
        REQUIRE(wait_until([&] {
            bool started = false;
            json::Object probe; probe.set("mode", "probe");
            REQUIRE(loader.service->command("files", "test", context(), std::move(probe)));
            REQUIRE(loader.wait([&](const auto& update) {
                const auto text = status(update); started = text == "probe:1";
                return text.starts_with("probe:");
            }));
            return started;
        }));
        if (std::string_view(mode) == "cancel") {
            json::Object cancel; cancel.set("mode", "cancel");
            REQUIRE(loader.service->command("files", "test", context(), std::move(cancel)));
        } else if (std::string_view(mode) == "all") loader.service->cancel_tasks();
        else if (std::string_view(mode) == "edit") loader.service->invalidate_document(1, 1);
        else if (std::string_view(mode) == "close") loader.service->invalidate_document(1);
        else if (std::string_view(mode) == "reload") loader.reload();
        else loader.service.reset();
        std::this_thread::sleep_for(1100ms);
        CHECK_FALSE(std::filesystem::exists(path));
        if (loader.service) {
            loader.probe(std::string_view(mode) == "reload" ? "probe:0" : "probe:1", std::string_view(mode) == "edit" ? 1 : 0);
            for (const auto& update : loader.updates) CHECK(status(update) != "write:complete");
        }
    }
}

TEST_CASE("plugin file IO: large escaped payloads survive the Lua write protocol") {
    VM vm(R"(b3ed.register_command('test',function(ctx,args)
        b3ed.start_task({id='write'},function()
            local r=b3ed.create_text_file({path=args.path,text=string.rep('\0',1048000)})
            assert(r.ok);return r
        end,function(original,result) assert(result.ok);b3ed.status(result.value.publication) end)
    end))");
    json::Object args; args.set("path", fs::to_utf8(vm.dir.path() / "file"));
    const auto token = vm.start(args);
    const auto waiting = vm.call("task_step", json::Object{}, token); REQUIRE(waiting.find("task_write_file"));
    const auto request = parse_write_operation(*waiting.find("task_write_file")); REQUIRE(request);
    CHECK(request->text == std::string(1048000, '\0'));
    auto writer = FileWrite::start(*request, nullptr); REQUIRE(writer);
    REQUIRE(wait_until([&] { return (*writer)->ready(); }));
    const auto result = (*writer)->take(); REQUIRE(valid_write_result(result));
    CHECK(*fs::read_file(request->path) == request->text);
    const auto done = plan_effects(vm.call("task_step", json::Object{}, token, &result), "snapshot"); REQUIRE(done);
    CHECK(done->status == "complete");
    Loader loader;
    const auto path = loader.dir.path() / "large";
    json::Object command; command.set("write", "create"); command.set("options", write_options(path, request->text));
    REQUIRE(loader.service->command("files", "test", context(), std::move(command)));
    loader.wait_status("write:complete"); CHECK(*fs::read_file(path) == request->text);
}

TEST_CASE("plugin file IO: host framing preserves bounded lines and a final request without newline") {
    test::TempDir dir;
    { std::ofstream(dir.path() / "main.lua") << "b3ed.register_command('test',function() end)"; }
    const auto executable = fs::executable_path(); REQUIRE(executable);
    const platform::ProcessOptions process{.argv = {fs::to_utf8(*executable), "--plugin-host"}};
    json::Object activation; activation.set("wire_version", 1); activation.set("method", "activate");
    activation.set("manifest", kManifest); activation.set("root", fs::to_utf8(dir.path()));
    const auto request = json::write(activation, {.indent = 0});
    const auto final = platform::run_process(process, request); REQUIRE(final);
    CHECK(final->exit_code == 0); REQUIRE(json::parse(final->out));
    CHECK(json::parse(final->out)->find("ok")->as_bool() == true);
    auto full = request; full.resize(kWireLimit, ' ');
    const auto exact = platform::run_process(process, full + '\n'); REQUIRE(exact);
    CHECK(exact->exit_code == 0); CHECK_FALSE(exact->out.empty());
    const auto overflow = platform::run_process(process, full + " \n"); REQUIRE(overflow);
    CHECK(overflow->exit_code == 2); CHECK(overflow->out.empty());
    const auto empty = platform::run_process(process); REQUIRE(empty);
    CHECK(empty->exit_code == 0); CHECK(empty->out.empty());
}

TEST_CASE("plugin file IO: cancelling a writer after staging removes its temporary file without joining") {
    test::TempDir dir;
    const auto path = dir.path() / "file"; { std::ofstream(path) << "original"; }
    auto gate = std::make_shared<WriteGate>(); ReleaseWriteGate release{gate};
    auto wakes = std::make_shared<std::atomic<int>>(0);
    const auto request = parse_write_request(write_options(path, "new", "original"), true); REQUIRE(request);
    auto writer = FileWrite::start(*request, [wakes] { ++*wakes; }, [gate, path, size = request->text.size()] {
        // Ждём записанный staging-файл, а не определённое число проверок отмены:
        // чтение исходника тоже проверяет отмену между своими блоками.
        for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
            if (entry.path() != path && entry.is_regular_file() && entry.file_size() == size) {
                gate->wait();
                break;
            }
        }
        return false;
    }); REQUIRE(writer);
    REQUIRE(wait_until([&] { return gate->entered.load() == 1; }));
    CHECK(*fs::read_file(path) == "original");
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()), std::filesystem::directory_iterator{}) == 2);
    const auto parallel = fs::write_file_checked(path, "parallel", std::string("original"), {});
    REQUIRE(parallel.error); CHECK(parallel.error->code == fs::kErrorConflict); CHECK_FALSE(parallel.published);
    const auto before = std::chrono::steady_clock::now(); writer->reset();
    CHECK(std::chrono::steady_clock::now() - before < 1s);
    gate->open(); REQUIRE(wait_until([&] { return wakes->load() == 1; }));
    CHECK(*fs::read_file(path) == "original");
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()), std::filesystem::directory_iterator{}) == 1);
}

TEST_CASE("plugin file IO: write timeout reports unknown until the blocked operation has finished cleanup") {
    test::TempDir dir;
    const auto path = dir.path() / "file";
    auto gate = std::make_shared<WriteGate>(); ReleaseWriteGate release{gate};
    auto wakes = std::make_shared<std::atomic<int>>(0);
    auto request = parse_write_request(write_options(path, "new"), false); REQUIRE(request); request->timeout = 50ms;
    auto writer = FileWrite::start(*request, [wakes] { ++*wakes; }, [gate] { gate->wait(); return false; }); REQUIRE(writer);
    REQUIRE(wait_until([&] { return gate->entered.load() == 1; }));
    REQUIRE(wait_until([&] { return (*writer)->ready(); }));
    const auto timeout = (*writer)->take(); CHECK(error_code(timeout) == "timeout");
    CHECK(*timeout.find("publication")->as_string() == "unknown");
    gate->open(); REQUIRE(wait_until([&] { return wakes->load() == 1; }));
    const auto settled = (*writer)->take(); CHECK(error_code(settled) == "timeout");
    CHECK(*settled.find("publication")->as_string() == "none"); CHECK_FALSE(std::filesystem::exists(path));
}

TEST_CASE("plugin file IO: cancelled writers retain capacity until their workers actually finish") {
    test::TempDir dir;
    auto gate = std::make_shared<WriteGate>(); ReleaseWriteGate release{gate};
    auto wakes = std::make_shared<std::atomic<int>>(0);
    const auto request = parse_write_request(write_options(dir.path() / "file", "new"), false); REQUIRE(request);
    std::vector<std::shared_ptr<FileWrite>> writers;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (writers.size() < FileWrite::kLimit && std::chrono::steady_clock::now() < deadline) {
        auto writer = FileWrite::start(*request, [wakes] { ++*wakes; }, [gate] { gate->wait(); return false; });
        if (writer) writers.push_back(std::move(*writer)); else std::this_thread::sleep_for(5ms);
    }
    REQUIRE(writers.size() == FileWrite::kLimit);
    CHECK_FALSE(FileWrite::start(*request, nullptr));
    writers.clear(); CHECK_FALSE(FileWrite::start(*request, nullptr));
    gate->open(); REQUIRE(wait_until([&] { return wakes->load() == static_cast<int>(FileWrite::kLimit); }));
    CHECK_FALSE(std::filesystem::exists(dir.path() / "file"));
    auto writer = FileWrite::start(*request, [wakes] { ++*wakes; }); REQUIRE(writer);
    REQUIRE(wait_until([&] { return (*writer)->ready(); })); CHECK((*writer)->take().find("ok")->as_bool() == true);
}
}

TEST_CASE("plugin file IO: explicit path bases and options are validated without filesystem access") {
    test::TempDir dir;
    const auto normal = parse_read_request(options(dir.path() / "outside.txt")); REQUIRE(normal);
    CHECK(normal->max_bytes == kMaxReadBytes); CHECK(normal->timeout == 5s);
    json::Object relative; relative.set("path", "../other/file.txt"); relative.set("base", fs::to_utf8(dir.path()));
    const auto joined = parse_read_request(relative); REQUIRE(joined);
    CHECK(joined->path == dir.path() / "../other/file.txt");
    CHECK(parse_read_request(read_request_value(*joined)));
    for (const auto* raw : {R"({"path":"relative"})", R"({"path":"x","base":"relative"})", R"({"path":""})",
                            R"({"path":"x\u0000y"})", R"({"path":"/x","max_bytes":-1})", R"({"path":"/x","max_bytes":1048577})",
                            R"({"path":"/x","max_bytes":1.5})", R"({"path":"/x","timeout_ms":0})",
                            R"({"path":"/x","timeout_ms":30001})", R"({"path":"/x","extra":true})"}) {
        const auto value = json::parse(raw); REQUIRE(value); CHECK_FALSE(parse_read_request(*value));
    }
}

TEST_CASE("plugin file IO: UTF-8 reads preserve BOM, newlines, empty content and embedded NUL") {
    test::TempDir dir;
    const auto path = dir.path() / "Пример é.txt";
    const std::string contents = std::string("\xef\xbb\xbf") + "é🙂\r\n" + std::string("\0end", 4);
    { std::ofstream(path, std::ios::binary) << contents; }
    auto request = parse_read_request(options(path, contents.size())); REQUIRE(request);
    const auto result = read_text_file(*request); CHECK(valid_read_result(result, contents.size()));
    CHECK(result.find("ok")->as_bool() == true); CHECK(text_value(result) == contents);
    request->max_bytes = contents.size() - 1; CHECK(error_code(read_text_file(*request)) == "too_large");
    { std::ofstream(path, std::ios::binary | std::ios::trunc); }
    request->max_bytes = 0; CHECK(read_text_file(*request).find("ok")->as_bool() == true);
    CHECK(text_value(read_text_file(*request)).empty());
}

TEST_CASE("plugin file IO: invalid UTF-8, missing files and special targets are data errors") {
    test::TempDir dir;
    const auto path = dir.path() / "bad.txt";
    { std::ofstream(path, std::ios::binary) << '\xff'; }
    CHECK(error_code(read_text_file(*parse_read_request(options(path)))) == "invalid_utf8");
    CHECK(error_code(read_text_file(*parse_read_request(options(dir.path())))) == "not_regular");
    CHECK(error_code(read_text_file(*parse_read_request(options(dir.path() / "missing")))) == "io");
    CHECK(valid_read_result(read_error("io", "error"), 0));
    CHECK_FALSE(valid_read_result(json::Object{}, kMaxReadBytes));
}

TEST_CASE("plugin file IO: coroutine resumes with one response and can read again after yielding") {
    VM vm;
    json::Object args; args.set("options", options(vm.dir.path() / "data")); args.set("twice", true); args.set("sleep", true);
    const auto token = vm.start(std::move(args));
    auto waiting = vm.call("task_step", json::Object{}, token);
    REQUIRE(waiting.find("task_read_file")); CHECK(parse_task_wait(waiting));
    CHECK(vm.call("task_step", json::Object{}, token).find("ok")->as_bool() == false);
    const auto response = json::parse(R"({"ok":true,"text":"é🙂"})"); REQUIRE(response);
    waiting = vm.call("task_step", json::Object{}, token, &*response); REQUIRE(waiting.find("task_read_file"));
    waiting = vm.call("task_step", json::Object{}, token, &*response); CHECK(*parse_task_wait(waiting) == 1ms);
    const auto complete = plan_effects(vm.call("task_step", json::Object{}, token), "snapshot"); REQUIRE(complete);
    CHECK(complete->status == "read:1:é🙂");
}

TEST_CASE("plugin file IO: resume rejects oversized results and stale replies without consuming a suspended task") {
    VM vm;
    json::Object args; args.set("options", options(vm.dir.path() / "data", 1));
    const auto token = vm.start(std::move(args)); REQUIRE(vm.call("task_step", json::Object{}, token).find("task_read_file"));
    const auto invalid = json::parse(R"({"ok":true,"text":"XX"})"); REQUIRE(invalid);
    CHECK(vm.call("task_step", json::Object{}, token, &*invalid).find("ok")->as_bool() == false);
    const auto response = read_error("io", "missing", 2);
    const auto complete = plan_effects(vm.call("task_step", json::Object{}, token, &response), "snapshot"); REQUIRE(complete);
    CHECK(complete->status == "io_error:io");
    CHECK(vm.call("task_step", json::Object{}, token, &response).find("ok")->as_bool() == false);
}

TEST_CASE("plugin file IO: context restrictions and malformed options remain catchable Lua errors") {
    VM vm(R"(
        assert(not pcall(b3ed.read_text_file,{path='/tmp/file'}))
        b3ed.register_command('test',function()
            assert(not pcall(b3ed.read_text_file,{path='/tmp/file'}))
            b3ed.start_task({id='read'},function()
                assert(not pcall(b3ed.read_text_file,{path='relative'}))
                assert(not pcall(function() string.gsub('x','x',function()
                    b3ed.read_text_file({path='/tmp/file'});return 'x'
                end) end))
                b3ed.task_yield();return true
            end,function(original,result) assert(result.ok);b3ed.status('caught') end)
        end)
    )");
    const auto token = vm.start(json::Object{});
    const auto yield = vm.call("task_step", json::Object{}, token); CHECK_FALSE(yield.find("task_read_file"));
    const auto result = plan_effects(vm.call("task_step", json::Object{}, token), "snapshot"); REQUIRE(result); CHECK(result->status == "caught");
}

TEST_CASE("plugin file IO: service reads outside the plugin root and preserves its VM after errors") {
    Loader loader;
    const auto path = loader.dir.path() / "shared.txt";
    { std::ofstream(path) << "data é🙂"; }
    loader.read(path); loader.wait_status("read:1:data é🙂"); loader.probe();
    loader.read(loader.dir.path() / "missing"); loader.wait_status("io_error:io"); loader.probe("probe:2");
    for (const auto& update : loader.updates) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin file IO: a full-size file survives worst-case JSON escaping and protected Lua delivery") {
    test::TempDir dir;
    const auto path = dir.path() / "null-bytes.txt";
    const std::string contents(kMaxReadBytes, '\0');
    { std::ofstream(path, std::ios::binary) << contents; }
    const auto executable = fs::executable_path(); REQUIRE(executable);
    const auto request = parse_read_request(options(path)); REQUIRE(request);
    auto wakes = std::make_shared<std::atomic<int>>(0);
    auto read = FileRead::start(*executable, *request, [wakes] { ++*wakes; }); REQUIRE(read);
    REQUIRE(wait_until([&] { return wakes->load() > 0; }));
    const auto response = (*read)->take(); INFO(json::write(response)); REQUIRE(response.find("ok")->as_bool() == true);
    CHECK(text_value(response) == contents);
    VM vm(R"(b3ed.register_command('test',function(ctx,args)
        b3ed.start_task({id='read'},function() local r=b3ed.read_text_file(args);assert(r.ok);return #r.text end,
            function(original,result) assert(result.ok);b3ed.status(tostring(result.value)) end)
    end))");
    const auto token = vm.start(options(path)); REQUIRE(vm.call("task_step", json::Object{}, token).find("task_read_file"));
    const auto done = plan_effects(vm.call("task_step", json::Object{}, token, &response), "snapshot"); REQUIRE(done);
    CHECK(done->status == "1048576");
}

TEST_CASE("plugin file IO: suspended IO retains its global deadline without timer polling") {
    const TaskSchedule::Clock::time_point start{};
    TaskSchedule schedule(start); schedule.suspend();
    CHECK_FALSE(schedule.runnable(start + 1s));
    CHECK(schedule.wake_at() == start + 30s);
    CHECK_FALSE(schedule.expired(start + 29s));
    CHECK(schedule.expired(start + 30s));
}

TEST_CASE("plugin file IO: symlinks and parent components retain normal filesystem semantics") {
    test::TempDir dir;
    const auto base = dir.path() / "base";
    const auto outside = dir.path() / "outside";
    std::filesystem::create_directories(base);
    std::filesystem::create_directories(outside / "sub");
    std::error_code symlink_error;
    std::filesystem::create_directory_symlink(outside / "sub", base / "link", symlink_error);
#ifdef _WIN32
    if (symlink_error) { MESSAGE("Symlink test requires Windows Developer Mode or privilege"); return; }
#else
    REQUIRE_FALSE(symlink_error);
#endif
    { std::ofstream(base / "file") << "wrong"; std::ofstream(outside / "file") << "correct"; }
    json::Object value; value.set("path", "link/../file"); value.set("base", fs::to_utf8(base));
    const auto request = parse_read_request(value); REQUIRE(request);
    CHECK(text_value(read_text_file(*request)) == "correct");
}

TEST_CASE("plugin file IO: blocked reads do not block commands in another plugin") {
    test::TempDir helper; Loader loader(fake_reader(helper));
    const auto other = loader.dir.path() / "other"; std::filesystem::create_directories(other);
    auto manifest = json::parse(kManifest); REQUIRE(manifest); manifest->as_object()->set("id", "other");
    { std::ofstream(other / "plugin.json") << json::write(*manifest);
      std::ofstream(other / "main.lua") << "b3ed.register_command('test',function() b3ed.status('other_alive') end)"; }
    loader.reload(); loader.read(helper.path() / "slow", 30000);
    REQUIRE(wait_until([&] { return std::filesystem::exists(helper.path() / "slow.started"); }));
    REQUIRE(loader.service->command("other", "test", context(), json::Object{}));
    loader.wait_status("other_alive"); loader.probe();
    loader.service->cancel_tasks();
}

TEST_CASE("plugin file IO: replacement releases a blocked operation and only completes its new token") {
    test::TempDir helper; Loader loader(fake_reader(helper));
    loader.read(helper.path() / "slow", 30000);
    REQUIRE(wait_until([&] { return std::filesystem::exists(helper.path() / "slow.started"); }));
    const auto file = helper.path() / "new.txt"; { std::ofstream(file) << "new"; }
    loader.read(file); loader.wait_status("read:1:new"); loader.probe("probe:2");
    std::size_t completed = 0;
    for (const auto& update : loader.updates) {
        if (status(update).starts_with("read:")) ++completed;
        CHECK_FALSE(update.stopped);
    }
    CHECK(completed == 1);
}

TEST_CASE("plugin file IO: asynchronous worker errors and timeout do not stop the Lua host") {
    test::TempDir helper;
    Loader loader(fake_reader(helper));
    for (const auto* name : {"late", "bad", "exit", "overflow"}) {
        loader.read(helper.path() / name, std::string_view(name) == "late" ? 50 : 5000);
        loader.wait_status(std::string_view(name) == "late" ? "io_error:timeout" : "io_error:worker_failed");
    }
    loader.probe("probe:4");
    for (const auto& update : loader.updates) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin file IO: cancellation and version changes release blocked reads while preserving the host") {
    for (const auto* mode : {"cancel", "all", "edit", "close", "reload"}) {
        INFO(std::string(mode)); test::TempDir helper; Loader loader(fake_reader(helper));
        loader.read(helper.path() / "slow", 30000);
        REQUIRE(wait_until([&] { return std::filesystem::exists(helper.path() / "slow.started"); }));
        loader.probe();
        std::int64_t version = 0;
        if (std::string_view(mode) == "cancel") {
            json::Object args; args.set("mode", "cancel"); REQUIRE(loader.service->command("files", "test", context(), std::move(args)));
        } else if (std::string_view(mode) == "all") loader.service->cancel_tasks();
        else if (std::string_view(mode) == "edit") { loader.service->invalidate_document(1, 1); version = 1; }
        else if (std::string_view(mode) == "close") loader.service->invalidate_document(1);
        else loader.reload();
        loader.probe(std::string_view(mode) == "reload" ? "probe:0" : "probe:1", version);
        const auto path = helper.path() / "valid"; { std::ofstream(path) << "again"; }
        loader.read(path, 5000, version); loader.wait_status("read:1:again");
        for (const auto& update : loader.updates) CHECK_FALSE(update.stopped);
    }
}

TEST_CASE("plugin file IO: service shutdown closes its wake gate without waiting for a blocked reader") {
    test::TempDir helper;
    Loader loader(fake_reader(helper)); loader.read(helper.path() / "slow", 30000);
    REQUIRE(wait_until([&] { return std::filesystem::exists(helper.path() / "slow.started"); }));
    const auto before = std::chrono::steady_clock::now(); loader.service.reset();
    CHECK(std::chrono::steady_clock::now() - before < 1s);
}

TEST_CASE("plugin file IO: completed reads retain their result even when delivery is later than the IO timeout") {
    test::TempDir helper;
    const auto executable = fake_reader(helper);
    auto request = *parse_read_request(options(helper.path() / "late", kMaxReadBytes, 1000));
    auto wakes = std::make_shared<std::atomic<int>>(0);
    auto read = FileRead::start(executable, request, [wakes] { ++*wakes; }); REQUIRE(read);
    REQUIRE(wait_until([&] { return wakes->load() > 0; }));
    std::this_thread::sleep_for(1100ms);
    CHECK(text_value((*read)->take()) == "late");
}
