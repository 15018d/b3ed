// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <condition_variable>
#include <fstream>
#include <ranges>
#include "plugins/runtime.hpp"
#include "plugins/service.hpp"
#include "plugins/effects.hpp"
#include "plugins/tasks.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;
namespace {
std::string manifest_text(std::string_view id = "tasks", bool events = false) {
    auto value = json::parse(R"({"api_version":1,"id":"tasks","name":"Tasks","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})"); REQUIRE(value);
    value->as_object()->set("id", std::string(id));
    if (events) value->as_object()->set("events", json::Array{"document_changed", "document_closed"});
    return json::write(*value);
}
Context context(std::int64_t buffer = 1, std::int64_t version = 0, std::string text = "captured", bool closed = false) {
    json::Object metadata; metadata.set("buffer", buffer); metadata.set("version", version); metadata.set("text", std::move(text));
    metadata.set("closed", closed); metadata.set("path", "a.txt"); metadata.set("read_only", closed);
    Context result; result.metadata = std::move(metadata); result.focus = "original"; return result;
}
json::Value args(std::string mode, std::string id = "scan") {
    json::Object result; result.set("mode", std::move(mode)); result.set("id", std::move(id)); return result;
}
struct VM {
    test::TempDir dir;
    std::unique_ptr<Runtime> runtime;
    explicit VM(std::string_view script) {
        std::ofstream(dir.path() / "main.lua") << script;
        auto manifest = parse_manifest(manifest_text()); REQUIRE(manifest); manifest->root = dir.path();
        runtime = std::make_unique<Runtime>(std::move(*manifest)); REQUIRE(call("activate").find("ok")->as_bool() == true);
    }
    json::Value call(std::string method, json::Value arguments = json::Object{}, std::int64_t token = 0, std::int64_t buffer = 1) {
        json::Object request; request.set("method", std::move(method)); request.set("name", "test"); request.set("args", std::move(arguments));
        request.set("token", token); request.set("context", context(buffer).metadata); return runtime->call(request);
    }
    std::int64_t start(json::Value arguments = json::Object{}, std::int64_t buffer = 1) {
        const auto plan = plan_effects(call("command", std::move(arguments), 0, buffer), "captured"); REQUIRE(plan); REQUIRE_FALSE(plan->tasks.empty());
        return plan->tasks.front().token;
    }
    Effects finish(std::int64_t token, int* steps = nullptr) {
        for (int i = 1; i <= 2000; ++i) {
            const auto result = call("task_step", json::Object{}, token, 999);
            if (result.find("task_pending")) continue;
            if (steps) *steps = i;
            const auto plan = plan_effects(result, "captured"); REQUIRE(plan); return *plan;
        }
        FAIL("Task did not finish"); return {};
    }
};
constexpr auto kWorker = R"(
local n=0
b3ed.register_command('test',function(ctx,args)
    local mode=args.mode or 'loop'
    if mode=='probe' then b3ed.status('probe:'..n);return end
    if mode=='cancel' then b3ed.cancel_task(args.id or 'scan');return end
    if mode=='hang' then while true do pcall(function() while true do end end) end end
    b3ed.start_task({id=args.id or 'scan'},function(original)
        if mode=='finite' then return {text=original.text} end
        while true do pcall(function() while true do n=n+1 end end) end
    end,function(original,result)
        assert(original.buffer==ctx.buffer and original.version==ctx.version)
        b3ed.status(result.ok and 'done:'..result.value.text or 'error:'..result.error)
    end)
    b3ed.status('started:'..(args.id or 'scan'))
end)
)";
constexpr auto kSleeper = R"(
local phase=0
b3ed.register_command('test',function(ctx,args)
    if args.mode=='probe' then b3ed.status('probe:'..phase);return end
    if args.mode=='cancel' then b3ed.cancel_task(args.id or 'scan');return end
    b3ed.start_task({id=args.id or 'scan'},function(original)
        phase=1;b3ed.task_sleep(args.delay or 20000);phase=2
        return original.text
    end,function(original,result)
        assert(result.ok);b3ed.status('slept:'..original.buffer..':'..result.value)
    end)
    b3ed.status('waiting:'..(args.id or 'scan'))
end)
)";
void install(const std::filesystem::path& root, std::string_view id, std::string script, bool events = false) {
    const auto dir = root / std::string(id); std::filesystem::create_directories(dir);
    std::ofstream(dir / "plugin.json") << manifest_text(id, events); std::ofstream(dir / "main.lua") << script;
}

std::string status(const Update& update) {
    const auto plan = plan_effects(update.result, "captured"); return plan ? plan->status : "";
}
struct Loader {
    test::TempDir dir;
    std::mutex mutex; std::condition_variable condition;
    std::atomic<int> wakes{0};
    Service service{[this] { const std::scoped_lock lock(mutex); ++wakes; condition.notify_all(); }};
    std::vector<Update> observed;
    bool wait(const std::function<bool(const Update&)>& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (std::chrono::steady_clock::now() < deadline) {
            auto ready = service.take(); bool found = false;
            for (auto& update : ready) { found = predicate(update) || found; observed.push_back(std::move(update)); }
            if (found) return true;
            std::unique_lock lock(mutex); condition.wait_for(lock, 10ms);
        }
        return false;
    }
    void load() { service.reload(dir.path(), {}); REQUIRE(wait([](const auto& update) { return update.catalog != nullptr; })); }
    void wait_status(std::string_view wanted) { CAPTURE(std::string(wanted)); REQUIRE(wait([&](const auto& update) { return status(update) == wanted; })); }
    std::string probe(Context captured = context(), std::string plugin = "tasks") {
        REQUIRE(service.command(plugin, "test", std::move(captured), args("probe")));
        REQUIRE(wait([&](const auto& update) { return update.plugin == plugin && status(update).starts_with("probe:"); }));
        for (const auto& update : std::views::reverse(observed))
            if (update.plugin == plugin && status(update).starts_with("probe:")) return status(update);
        return {};
    }
    std::string running_probe() {
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (std::chrono::steady_clock::now() < deadline) {
            auto value = probe();
            if (value != "probe:0") return value;
            std::this_thread::sleep_for(1ms);
        }
        FAIL("Task did not make progress"); return {};
    }
};
}

TEST_CASE("plugin tasks: original context, JSON results and explicit yields survive small resumes") {
    VM vm(R"(b3ed.register_command('test',function(ctx)
        b3ed.start_task({id='scan'},function(original)
            assert(original.text=='captured');b3ed.task_yield();b3ed.task_yield();return {word='Бета',count=42}
        end,function(original,result)
            assert(original.buffer==1 and result.ok and result.value.count==42);b3ed.status(result.value.word)
        end)
    end))");
    int steps = 0; const auto plan = vm.finish(vm.start(), &steps); CHECK(steps >= 3); CHECK(plan.status == "Бета");
}
TEST_CASE("plugin tasks: instruction hooks yield automatically and dropping stuck work preserves its host") {
    VM vm(kWorker); const auto token = vm.start(args("loop"));
    const auto pending = vm.call("task_step", json::Object{}, token); REQUIRE(pending.find("task_pending"));
    CHECK(pending.find("task_pending")->as_bool() == true);
    REQUIRE(vm.call("task_drop", json::Object{}, token).find("ok")->as_bool() == true);
    CHECK(vm.call("task_step", json::Object{}, token).find("ok")->as_bool() == false);
    const auto probe = plan_effects(vm.call("command", args("probe")), "captured"); REQUIRE(probe); CHECK(probe->status != "probe:0");
    CHECK(vm.finish(vm.start(args("finite"))).status == "done:captured");
}
TEST_CASE("plugin tasks: task errors and invalid JSON results invoke callbacks without stopping the host") {
    VM vm(R"(b3ed.register_command('test',function(ctx,args)
        b3ed.start_task({id='scan'},function()
            if args.mode=='effect' then b3ed.status('forbidden') end
            if args.mode=='function' then return function() end end
            if args.mode=='cycle' then local t={};t.self=t;return t end
            error('work failed')
        end,function(original,result) assert(not result.ok and result.error);b3ed.status('recovered') end)
    end))");
    for (const auto* mode : {"effect", "function", "cycle", "error"}) CHECK(vm.finish(vm.start(args(mode))).status == "recovered");
}
TEST_CASE("plugin tasks: empty error messages still roll back handlers and completion effects") {
    VM vm(R"(b3ed.register_command('test',function(ctx,args)
        b3ed.start_task({id='scan'},function()
            if args.mode=='work' then error('') end
            return 1
        end,function(original,result)
            if args.mode=='callback' then b3ed.status('WRONG');error('') end
            assert(not result.ok and result.error~='');b3ed.status('work_failed')
        end)
        if args.mode=='handler' then b3ed.status('WRONG');error('') end
    end))");
    const auto failed = vm.call("command", args("handler")); CHECK(failed.find("ok")->as_bool() == false); CHECK_FALSE(failed.find("effects"));
    CHECK(vm.finish(vm.start(args("work"))).status == "work_failed");
    const auto token = vm.start(args("callback")); const auto callback = vm.call("task_step", json::Object{}, token);
    CHECK(callback.find("ok")->as_bool() == false); CHECK_FALSE(callback.find("effects"));
    CHECK(vm.finish(vm.start(args("work"))).status == "work_failed");
}
TEST_CASE("plugin tasks: replacements and cancellation are transactional and scoped to documents") {
    VM vm(R"(b3ed.register_command('test',function(ctx,args)
        if args.mode=='cancel' then b3ed.cancel_task('scan');return end
        b3ed.start_task({id='scan'},function() b3ed.task_yield();return 42 end,
            function(original,result) b3ed.status(tostring(original.buffer)) end)
        if args.mode=='fail' then error('rollback') end
    end))");
    const auto first = vm.start(); const auto other = vm.start(json::Object{}, 2);
    CHECK(vm.call("command", args("fail")).find("ok")->as_bool() == false);
    CHECK(vm.finish(first).status == "1");
    const auto old = vm.start(); const auto replacement = vm.start();
    CHECK(vm.call("task_step", json::Object{}, old).find("ok")->as_bool() == false);
    CHECK(vm.call("command", args("cancel")).find("ok")->as_bool() == true);
    CHECK(vm.call("task_step", json::Object{}, replacement).find("ok")->as_bool() == false);
    CHECK(vm.finish(other).status == "2");
}
TEST_CASE("plugin tasks: local quotas preserve previous work and reject mixed starts") {
    VM vm(kWorker);
    std::vector<std::int64_t> tokens;
    for (int i = 0; i < 4; ++i) tokens.push_back(vm.start(args("loop", "scan" + std::to_string(i))));
    CHECK(vm.call("command", args("loop", "extra")).find("ok")->as_bool() == false);
    for (const auto token : tokens) CHECK(vm.call("task_step", json::Object{}, token).find("task_pending") != nullptr);
    for (int i = 0; i < 4; ++i) CHECK(vm.call("command", args("cancel", "scan" + std::to_string(i))).find("ok")->as_bool() == true);
    CHECK(vm.finish(vm.start(args("finite"))).status == "done:captured");
    VM mixed(R"(b3ed.register_command('test',function(ctx,args)
        if args.before then b3ed.edit({{start=0,finish=0,text='x'}}) end
        b3ed.start_task({id='scan'},function() return 1 end,function() end)
        if not args.before then b3ed.show_panel({id='report',title='Report'}) end
    end))");
    for (const bool before : {false, true}) { json::Object value; value.set("before", before); CHECK(mixed.call("command", value).find("ok")->as_bool() == false); }
    const auto invalid = json::parse(R"({"ok":true,"effects":[{"type":"start_task","id":"scan","token":1},{"type":"decorations","options":{"id":"marks","ranges":[]}}]})");
    REQUIRE(invalid); CHECK_FALSE(plan_effects(*invalid, ""));
}
TEST_CASE("plugin tasks: cancellation may accompany resource cleanup") {
    VM vm(R"(b3ed.register_command('test',function()
        b3ed.cancel_task('scan');b3ed.clear_decorations('marks')
    end))");
    const auto plan = plan_effects(vm.call("command"), "captured"); REQUIRE(plan);
    CHECK(plan->tasks.size() == 1); CHECK(plan->decorations.size() == 1);
}
TEST_CASE("plugin tasks: service advances work fairly and cancellation keeps the same VM alive") {
    Loader loader; install(loader.dir.path(), "tasks", kWorker); loader.load();
    REQUIRE(loader.service.command("tasks", "test", context(), args("loop"))); loader.wait_status("started:scan");
    const auto before = loader.running_probe(); CHECK(before != "probe:0");
    loader.service.cancel_tasks(); const auto stopped = loader.probe(); CHECK(loader.probe() == stopped);
    REQUIRE(loader.service.command("tasks", "test", context(), args("finite"))); loader.wait_status("done:captured");
    for (const auto& update : loader.observed) CHECK_FALSE(update.stopped);
}
TEST_CASE("plugin tasks: document invalidation stops work without running a stale completion") {
    Loader loader; install(loader.dir.path(), "tasks", kWorker); loader.load();
    REQUIRE(loader.service.command("tasks", "test", context(), args("loop"))); loader.wait_status("started:scan");
    REQUIRE(loader.running_probe() != "probe:0"); loader.service.invalidate_document(1, 1);
    const auto stopped = loader.probe(context(1, 1)); CHECK(loader.probe(context(1, 1)) == stopped);
    for (const auto& update : loader.observed) { CHECK_FALSE(update.stopped); CHECK_FALSE(status(update).starts_with("done:")); }
}
TEST_CASE("plugin tasks: cancel discards a completed callback still waiting in the UI queue") {
    Loader loader; install(loader.dir.path(), "tasks", kWorker); loader.load();
    REQUIRE(loader.service.command("tasks", "test", context(), args("finite")));
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    { std::unique_lock lock(loader.mutex); loader.condition.wait_until(lock, deadline, [&] { return loader.wakes >= 4; }); }
    REQUIRE(loader.wakes >= 4); // каталог, активация, старт, завершение
    loader.service.cancel_tasks(); loader.probe();
    for (const auto& update : loader.observed) CHECK(status(update) != "done:captured");
}
TEST_CASE("plugin document events: changes coalesce with the latest snapshot and original version interval") {
    Loader loader;
    install(loader.dir.path(), "tasks", R"(
        b3ed.register_command('test',function() end)
        b3ed.on('document_changed',function(ctx,event)
            b3ed.status(ctx.text..':'..event.previous_version..':'..event.version..':'..event.count..':'..event.cause)
        end)
        b3ed.on('document_closed',function() end)
    )", true);
    loader.load();
    for (int i = 1; i <= 5; ++i) {
        json::Object change; change.set("previous_version", i - 1); change.set("version", i); change.set("count", 1); change.set("cause", "edit");
        loader.service.invalidate_document(1, i);
        REQUIRE(loader.service.event("document_changed", context(1, i, "text" + std::to_string(i)), 0, std::move(change)));
    }
    loader.wait_status("text5:0:5:5:edit");
    int delivered = 0; for (const auto& update : loader.observed) if (status(update).starts_with("text")) ++delivered;
    CHECK(delivered == 1);
}
TEST_CASE("plugin document events: close bypasses a full command queue and cancels pending change notifications") {
    Loader loader;
    install(loader.dir.path(), "tasks", R"(
        b3ed.register_command('test',function() end)
        b3ed.on('document_changed',function() b3ed.status('WRONG') end)
        b3ed.on('document_closed',function(ctx) assert(ctx.closed and ctx.read_only);b3ed.status('closed') end)
    )", true);
    install(loader.dir.path(), "blocked", kWorker); loader.load();
    REQUIRE(loader.service.command("blocked", "test", context(), args("hang")));
    REQUIRE(loader.wait([](const auto& update) { return update.plugin == "blocked"; }));
    for (int i = 0; i < 16; ++i) REQUIRE(loader.service.event("startup", {}));
    CHECK_FALSE(loader.service.event("startup", {}));
    REQUIRE(loader.service.event("document_changed", context()));
    REQUIRE(loader.service.event("document_closed", context(1, 0, "", true)));
    loader.wait_status("closed");
    for (const auto& update : loader.observed) CHECK(status(update) != "WRONG");
}
TEST_CASE("plugin tasks: reload cancels old tasks and lazy hosts remain usable") {
    Loader loader; install(loader.dir.path(), "tasks", kWorker); loader.load();
    REQUIRE(loader.service.command("tasks", "test", context(), args("loop"))); loader.wait_status("started:scan");
    loader.load(); CHECK(loader.probe() == "probe:0");
    REQUIRE(loader.service.command("tasks", "test", context(), args("finite"))); loader.wait_status("done:captured");
}

TEST_CASE("plugin tasks: cancel also prevents starts from commands still queued behind another host") {
    Loader loader; install(loader.dir.path(), "tasks", kWorker); install(loader.dir.path(), "blocked", kWorker); loader.load();
    REQUIRE(loader.service.command("blocked", "test", context(), args("hang")));
    REQUIRE(loader.wait([](const auto& update) { return update.plugin == "blocked"; }));
    REQUIRE(loader.service.command("tasks", "test", context(), args("loop")));
    loader.service.cancel_tasks(); loader.wait_status("started:scan"); CHECK(loader.probe() == "probe:0");
    REQUIRE(loader.service.command("tasks", "test", context(), args("finite"))); loader.wait_status("done:captured");
}
TEST_CASE("plugin tasks: global quota releases rejected callbacks and cancel frees every owner") {
    Loader loader;
    for (int owner = 0; owner < 5; ++owner) install(loader.dir.path(), "owner" + std::to_string(owner), kWorker);
    loader.load();
    for (int owner = 0; owner < 4; ++owner) for (int task = 0; task < 4; ++task) {
        const auto id = "scan" + std::to_string(task);
        REQUIRE(loader.service.command("owner" + std::to_string(owner), "test", context(), args("loop", id)));
        loader.wait_status("started:" + id);
    }
    REQUIRE(loader.service.command("owner4", "test", context(), args("loop")));
    REQUIRE(loader.wait([](const auto& update) {
        const auto* error = update.result.find("error"); return error && error->as_string() && error->as_string()->find("task queue is full") != std::string::npos;
    }));
    CHECK(loader.probe(context(), "owner4") == "probe:0"); loader.service.cancel_tasks();
    REQUIRE(loader.service.command("owner4", "test", context(), args("finite"))); loader.wait_status("done:captured");
    for (const auto& update : loader.observed) CHECK_FALSE(update.stopped);
}
TEST_CASE("plugin tasks: automatic task chains terminate without disabling their owner") {
    Loader loader;
    install(loader.dir.path(), "tasks", R"(
        local count=0
        local function again()
            b3ed.start_task({id='scan'},function() return 1 end,function()
                count=count+1;again()
            end)
        end
        b3ed.register_command('test',function(ctx,args)
            if args.mode=='probe' then b3ed.status('probe:'..count) else again() end
        end)
    )");
    loader.load(); REQUIRE(loader.service.command("tasks", "test", context(), args("chain")));
    REQUIRE(loader.wait([](const auto& update) {
        const auto* error = update.result.find("error"); return error && error->as_string() && error->as_string()->find("chain is too deep") != std::string::npos;
    }));
    CHECK(loader.probe() == "probe:8");
    for (const auto& update : loader.observed) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin task waits: deadlines include suspended time and preserve the lifetime budget") {
    const TaskSchedule::Clock::time_point start{};
    TaskSchedule schedule(start);
    CHECK(schedule.runnable(start));
    CHECK_FALSE(schedule.expired(start));
    schedule.defer(start, 1500ms);
    CHECK_FALSE(schedule.runnable(start + 1499ms));
    CHECK(schedule.runnable(start + 1500ms));
    CHECK(schedule.wake_at() == start + 1500ms);
    schedule.defer(start + 20s, 20s);
    CHECK(schedule.wake_at() == start + 30s);
    CHECK_FALSE(schedule.expired(start + 29999ms));
    CHECK(schedule.expired(start + 30s));
}

TEST_CASE("plugin task waits: suspended slices still count against the step budget") {
    const TaskSchedule::Clock::time_point start{};
    TaskSchedule schedule(start);
    for (std::size_t i = 0; i + 1 < TaskSchedule::kMaxSteps; ++i) schedule.defer(start, 1ms);
    CHECK_FALSE(schedule.expired(start));
    schedule.defer(start, 1ms);
    CHECK(schedule.expired(start));
}

TEST_CASE("plugin task waits: continuation validation rejects malformed delays and editor effects") {
    const auto parse = [](std::string_view text) {
        const auto value = json::parse(text); REQUIRE(value); return parse_task_wait(*value);
    };
    CHECK(*parse(R"({"ok":true,"task_pending":true,"effects":[]})") == 0ms);
    CHECK(*parse(R"({"ok":true,"task_pending":true,"effects":[],"task_wait_ms":1})") == 1ms);
    CHECK(*parse(R"({"ok":true,"task_pending":true,"effects":[],"task_wait_ms":30000})") == 30s);
    for (const auto* delay : {"0", "-1", "30001", "1.5", "true", "null", "\"100\"", "{}"}) {
        const auto value = json::parse(std::string(R"({"ok":true,"task_pending":true,"effects":[],"task_wait_ms":)") + delay + "}");
        REQUIRE(value); CHECK_FALSE(parse_task_wait(*value));
    }
    for (const auto* value : {R"({"ok":false,"task_pending":true,"effects":[]})",
                              R"({"ok":true,"task_pending":false,"effects":[]})",
                              R"({"ok":true,"task_pending":true,"effects":[{"type":"status","text":"wrong"}]})",
                              R"({"ok":true,"task_pending":true})"}) CHECK_FALSE(parse(value));
}

TEST_CASE("plugin task waits: sleeping yields the host immediately and resumes the original context") {
    VM vm(R"(b3ed.register_command('test',function(ctx)
        b3ed.start_task({id='scan'},function(original)
            b3ed.task_sleep(1200);return original.text
        end,function(original,result)
            assert(original.buffer==1 and result.ok);b3ed.status(result.value)
        end)
    end))");
    const auto token = vm.start();
    const auto waiting = vm.call("task_step", json::Object{}, token);
    const auto delay = parse_task_wait(waiting); REQUIRE(delay); CHECK(*delay == 1200ms);
    CHECK(vm.finish(token).status == "captured");
}

TEST_CASE("plugin task waits: delay state belongs to one suspension and does not leak across tasks") {
    VM vm(R"(b3ed.register_command('test',function()
        b3ed.start_task({id='scan'},function()
            b3ed.task_sleep(10);b3ed.task_yield();b3ed.task_sleep(20);return 42
        end,function(original,result) assert(result.value==42);b3ed.status('done') end)
    end))");
    const auto token = vm.start();
    CHECK(*parse_task_wait(vm.call("task_step", json::Object{}, token)) == 10ms);
    CHECK(*parse_task_wait(vm.call("task_step", json::Object{}, token)) == 0ms);
    CHECK(*parse_task_wait(vm.call("task_step", json::Object{}, token)) == 20ms);
    CHECK(vm.finish(token).status == "done");
    const auto other = vm.start();
    CHECK(*parse_task_wait(vm.call("task_step", json::Object{}, other)) == 10ms);
    CHECK(vm.call("task_drop", json::Object{}, other).find("ok")->as_bool() == true);
    CHECK(vm.call("task_step", json::Object{}, other).find("ok")->as_bool() == false);
}

TEST_CASE("plugin task waits: invalid calls are ordinary errors and cannot create a stale delay") {
    VM vm(R"(
    assert(not pcall(b3ed.task_sleep,1))
    b3ed.register_command('test',function()
        assert(not pcall(b3ed.task_sleep,1))
        b3ed.start_task({id='scan'},function()
            for _,value in ipairs({0,-1,30001,1.5,'10',false,{},math.huge}) do
                assert(not pcall(b3ed.task_sleep,value))
            end
            assert(not pcall(b3ed.task_sleep))
            assert(not pcall(function()
                string.gsub('x','x',function() b3ed.task_sleep(10);return 'x' end)
            end))
            b3ed.task_yield();return true
        end,function(original,result)
            assert(result.ok and not pcall(b3ed.task_sleep,1));b3ed.status('recovered')
        end)
    end))");
    const auto token = vm.start();
    CHECK(*parse_task_wait(vm.call("task_step", json::Object{}, token)) == 0ms);
    CHECK(vm.finish(token).status == "recovered");
}

TEST_CASE("plugin task waits: service waits beyond an RPC watchdog without stopping its host") {
    Loader loader; install(loader.dir.path(), "tasks", kSleeper); loader.load();
    auto arguments = args("sleep"); arguments.as_object()->set("delay", 1200);
    const auto before = std::chrono::steady_clock::now();
    REQUIRE(loader.service.command("tasks", "test", context(), std::move(arguments)));
    loader.wait_status("slept:1:captured");
    CHECK(std::chrono::steady_clock::now() - before >= 1200ms);
    CHECK(loader.probe() == "probe:2");
    for (const auto& update : loader.observed) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin task waits: sleeping work leaves commands, other plugins and idle service unblocked") {
    Loader loader; install(loader.dir.path(), "tasks", kSleeper); install(loader.dir.path(), "other", kWorker); loader.load();
    REQUIRE(loader.service.command("tasks", "test", context(), args("sleep")));
    loader.wait_status("waiting:scan");
    CHECK(loader.running_probe() == "probe:1");
    REQUIRE(loader.service.command("other", "test", context(), args("finite")));
    loader.wait_status("done:captured");
    CHECK(loader.probe() == "probe:1");
    const auto wakes = loader.wakes.load();
    std::this_thread::sleep_for(100ms);
    CHECK(loader.wakes.load() == wakes);
    loader.service.cancel_tasks();
    CHECK(loader.probe() == "probe:1");
    for (const auto& update : loader.observed) CHECK_FALSE(update.stopped);
}

TEST_CASE("plugin task waits: cancellation, document changes and reload release sleeping work promptly") {
    for (const auto* mode : {"explicit", "all", "edit", "close", "reload"}) {
        INFO(std::string(mode));
        Loader loader; install(loader.dir.path(), "tasks", kSleeper); loader.load();
        REQUIRE(loader.service.command("tasks", "test", context(), args("sleep")));
        loader.wait_status("waiting:scan"); CHECK(loader.running_probe() == "probe:1");
        if (std::string_view(mode) == "explicit") REQUIRE(loader.service.command("tasks", "test", context(), args("cancel")));
        else if (std::string_view(mode) == "all") loader.service.cancel_tasks();
        else if (std::string_view(mode) == "edit") loader.service.invalidate_document(1, 1);
        else if (std::string_view(mode) == "close") loader.service.invalidate_document(1);
        else loader.load();
        const auto current = context(1, std::string_view(mode) == "edit" ? 1 : 0);
        CHECK(loader.probe(current) == (std::string_view(mode) == "reload" ? "probe:0" : "probe:1"));
        auto arguments = args("sleep"); arguments.as_object()->set("delay", 1);
        REQUIRE(loader.service.command("tasks", "test", current, std::move(arguments)));
        loader.wait_status("slept:1:captured");
        for (const auto& update : loader.observed) CHECK_FALSE(update.stopped);
    }
}

TEST_CASE("plugin task waits: replacement removes a delayed continuation while other documents still finish") {
    Loader loader; install(loader.dir.path(), "tasks", kSleeper); loader.load();
    REQUIRE(loader.service.command("tasks", "test", context(), args("sleep")));
    loader.wait_status("waiting:scan"); CHECK(loader.running_probe() == "probe:1");
    auto arguments = args("sleep"); arguments.as_object()->set("delay", 1);
    REQUIRE(loader.service.command("tasks", "test", context(2), arguments));
    loader.wait_status("slept:2:captured");
    REQUIRE(loader.service.command("tasks", "test", context(), std::move(arguments)));
    loader.wait_status("slept:1:captured");
    std::size_t completions = 0;
    for (const auto& update : loader.observed) {
        if (status(update).starts_with("slept:")) ++completions;
        CHECK_FALSE(update.stopped);
    }
    CHECK(completions == 2);
}
