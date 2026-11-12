// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <condition_variable>
#include <fstream>
#include "plugins/runtime.hpp"
#include "plugins/service.hpp"
#include "plugins/effects.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::plugins;
namespace {
constexpr auto kManifest = R"({"api_version":1,"id":"ui","name":"UI","entry":"main.lua","commands":[{"name":"pick","title":"Pick"}]})";
constexpr auto kOptions = R"({"placeholder":"Choose","items":[{"id":"a","label":"Alpha"},{"id":"b","label":"Бета","detail":"Detail","hint":"Hint"}]})";
constexpr auto kScript = R"(
b3ed.register_command('pick',function(ctx,args)
    b3ed.quick_pick({items={{id='a',label='Alpha'},{id='b',label='Beta'}}},function(original,result)
        assert(original.text=='captured' and original.focus==nil)
        b3ed.status(result.cancelled and result.reason or result.id)
    end)
end)
)";
void file(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path()); std::ofstream(path) << text;
}
Manifest manifest(const std::filesystem::path& root) {
    auto value = parse_manifest(kManifest); REQUIRE(value); value->root = root; return std::move(*value);
}
json::Value request(std::string method, std::int64_t token = 0, json::Value args = json::Object{}) {
    json::Object context; context.set("text", "captured");
    json::Object value; value.set("method", std::move(method)); value.set("name", "pick");
    value.set("token", token); value.set("args", std::move(args)); value.set("context", std::move(context)); return value;
}
std::int64_t token(const json::Value& result) {
    const auto plan = plan_effects(result, "captured"); REQUIRE(plan); REQUIRE(plan->quick_pick);
    return plan->quick_pick->token;
}
json::Value answer(bool cancel = false) {
    json::Object value; value.set("cancelled", cancel); value.set("id", "b"); value.set("index", 2);
    value.set("reason", cancel ? "cancelled" : "accepted"); value.set("query", "be"); return value;
}
Context context(json::Value value) { Context result; result.metadata = std::move(value); return result; }
struct Loader {
    std::mutex mutex; std::condition_variable condition;
    Service service{[this] { const std::scoped_lock lock(mutex); condition.notify_all(); }};
    std::deque<Update> wait(std::size_t count = 1) {
        std::deque<Update> output;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
        while (output.size() < count && std::chrono::steady_clock::now() < deadline) {
            auto ready = service.take(); for (auto& update : ready) output.push_back(std::move(update));
            if (output.size() >= count) break;
            std::unique_lock lock(mutex); condition.wait_for(lock, std::chrono::milliseconds(10));
        }
        return output;
    }
};
}
TEST_CASE("plugin quick pick: strict bounded descriptors preserve ids and Unicode labels") {
    const auto parsed = json::parse(kOptions); REQUIRE(parsed);
    const auto options = parse_quick_pick(*parsed); REQUIRE(options);
    REQUIRE(options->items.size() == 2); CHECK(options->items[1].label == "Бета");
    for (const auto text : {"{}", "[]", R"({"items":[]})", R"({"items":[{"label":"No id"}]})",
        R"({"items":[{"id":"a","label":"A"},{"id":"a","label":"B"}]})", R"({"items":[{"id":"a","label":"A","disabled":1}]})",
        R"({"items":[{"id":"a","label":"A\nB"}]})", R"({"items":[{"id":"a","label":"A","unknown":true}]})",
        R"({"items":[{"id":"a","label":"A"}],"unknown":true})"}) {
        const auto value = json::parse(text); REQUIRE(value); CHECK_FALSE(parse_quick_pick(*value));
    }
    auto many = *parsed; auto* array = many.as_object()->find("items")->as_array();
    for (int i = 0; i < 512; ++i) array->push_back(array->front());
    CHECK_FALSE(parse_quick_pick(many));
}
TEST_CASE("plugin quick pick: UI effects cannot mix with mutations or duplicate requests") {
    for (const auto text : {
        R"({"ok":true,"effects":[{"type":"quick_pick","token":0,"options":{"items":[{"id":"a","label":"A"}]}}]})",
        R"({"ok":true,"effects":[{"type":"quick_pick","token":1.0,"options":{"items":[{"id":"a","label":"A"}]}}]})",
        R"({"ok":true,"effects":[{"type":"quick_pick","token":1,"options":{"items":[{"id":"a","label":"A"}]}},{"type":"edit","edits":[{"start":0,"finish":0,"text":"x"}]}]})",
        R"({"ok":true,"effects":[{"type":"quick_pick","token":1,"options":{"items":[{"id":"a","label":"A"}]}},{"type":"quick_pick","token":2,"options":{"items":[{"id":"a","label":"A"}]}}]})"}) {
        const auto value = json::parse(text); REQUIRE(value); CHECK_FALSE(plan_effects(*value, ""));
    }
}
TEST_CASE("plugin quick pick: selection consumes callback exactly once with its original context") {
    const test::TempDir dir; file(dir.path() / "main.lua", kScript);
    Runtime runtime(manifest(dir.path())); REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
    const auto id = token(runtime.call(request("command")));
    const auto selected = runtime.call(request("ui_reply", id, answer()));
    const auto plan = plan_effects(selected, "captured"); REQUIRE(plan); CHECK(plan->status == "b");
    CHECK(runtime.call(request("ui_reply", id, answer())).find("ok")->as_bool() == false);
    CHECK(runtime.call(request("ui_drop", id)).find("ok")->as_bool() == true);
}
TEST_CASE("plugin quick pick: quota, cancellation and release do not leave callbacks behind") {
    const test::TempDir dir; file(dir.path() / "main.lua", kScript);
    Runtime runtime(manifest(dir.path())); REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
    auto id = token(runtime.call(request("command")));
    CHECK(runtime.call(request("command")).find("ok")->as_bool() == false);
    const auto cancelled = plan_effects(runtime.call(request("ui_reply", id, answer(true))), "captured"); REQUIRE(cancelled);
    CHECK(cancelled->status == "cancelled");
    for (int i = 0; i < 100; ++i) {
        const auto next = token(runtime.call(request("command"))); CHECK(next > id); id = next;
        REQUIRE(runtime.call(request("ui_drop", id)).find("ok")->as_bool() == true);
    }
}
TEST_CASE("plugin quick pick: failed invocations roll back callbacks including mixed effects") {
    const test::TempDir dir;
    const auto script = R"(
        b3ed.register_command('pick',function(ctx,args)
            if args.before then b3ed.edit({{start=0,finish=0,text='x'}}) end
            b3ed.quick_pick({items={{id='a',label='A'}}},function(ctx,result)
                if result.fail then error('callback failed') end
                b3ed.status('alive')
            end)
            if args.after then b3ed.run_command('editor.insert',{text='x'}) end
            if args.fail then error('after request') end
        end)
    )";
    file(dir.path() / "main.lua", script); Runtime runtime(manifest(dir.path()));
    REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
    for (const auto field : {"before", "after", "fail"}) {
        json::Object args; args.set(field, true);
        const auto failed = runtime.call(request("command", 0, args)); CHECK(failed.find("ok")->as_bool() == false); CHECK_FALSE(failed.find("effects"));
    }
    auto id = token(runtime.call(request("command")));
    json::Object failed; failed.set("fail", true);
    CHECK(runtime.call(request("ui_reply", id, failed)).find("ok")->as_bool() == false);
    id = token(runtime.call(request("command")));
    const auto recovered = plan_effects(runtime.call(request("ui_reply", id, answer())), "captured"); REQUIRE(recovered); CHECK(recovered->status == "alive");
}
TEST_CASE("plugin quick pick: oversized strings and activation UI requests are rejected") {
    const test::TempDir dir;
    file(dir.path() / "main.lua", "b3ed.quick_pick({items={{id='a',label='A'}}},function() end)");
    Runtime startup(manifest(dir.path())); CHECK(startup.call(request("activate")).find("ok")->as_bool() == false);
    file(dir.path() / "main.lua", R"(b3ed.register_command('pick',function()
        b3ed.quick_pick({items={{id='a',label=string.rep('x',1025)}}},function() end)
    end))");
    Runtime runtime(manifest(dir.path())); REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
    CHECK(runtime.call(request("command")).find("ok")->as_bool() == false);
}
TEST_CASE("plugin quick pick: replies bypass full command queues and stale generations cannot consume new callbacks") {
    const test::TempDir dir;
    auto queued_manifest = json::parse(kManifest); REQUIRE(queued_manifest);
    queued_manifest->as_object()->set("events", json::Array{"startup"});
    file(dir.path() / "ui/plugin.json", json::write(*queued_manifest));
    file(dir.path() / "ui/main.lua", std::string(kScript) + "\nb3ed.on('startup',function() b3ed.status('queued') end)");
    std::string blocked(kManifest); blocked.replace(blocked.find("\"ui\""), 4, "\"blocked\"");
    file(dir.path() / "blocked/plugin.json", blocked);
    file(dir.path() / "blocked/main.lua", "b3ed.register_command('pick',function() while true do pcall(function() while true do end end) end end)");
    Loader loader; const auto generation = loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    REQUIRE(loader.service.command("ui", "pick", context(*request("command").find("context")), json::Object{}));
    auto ready = loader.wait(2); REQUIRE(ready.size() == 2); const auto id = token(ready.back().result);
    const auto captured = ready.back().context;
    REQUIRE(loader.service.command("blocked", "pick", {}, json::Object{}));
    REQUIRE(loader.wait().size() == 1);  // активация перед зависшим вызовом
    for (int i = 0; i < 16; ++i) REQUIRE(loader.service.event("startup", {}));
    CHECK_FALSE(loader.service.event("startup", {}));
    REQUIRE(loader.service.reply("ui", generation, id, captured, answer(), 0, true, "original-focus"));
    // Ответ обгоняет обычные задания; дождаться их результатов, прежде чем снова
    // отправлять команду. Получение ответа само по себе ещё не опустошает очередь.
    ready = loader.wait(18); REQUIRE(ready.size() == 18); CHECK(ready[0].stopped);
    CHECK(ready[1].plugin == "ui"); CHECK(ready[1].focus == "original-focus");
    const auto plan = plan_effects(ready[1].result, "captured"); REQUIRE(plan); CHECK(plan->status == "b");
    for (std::size_t i = 2; i < ready.size(); ++i) {
        const auto queued = plan_effects(ready[i].result, "captured"); REQUIRE(queued); CHECK(queued->status == "queued");
    }
    REQUIRE(loader.service.command("ui", "pick", context(captured), json::Object{}));
    ready = loader.wait(); REQUIRE(ready.size() == 1); const auto second = token(ready[0].result);
    CHECK_FALSE(loader.service.reply("ui", generation, second, captured, answer(), 9));
    ready = loader.wait(); REQUIRE(ready.size() == 1); CHECK(ready[0].result.find("ok")->as_bool() == true);
    const auto next = loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    REQUIRE(loader.service.reply("ui", generation, second, captured, answer(), 0));
    REQUIRE(loader.service.command("ui", "pick", context(captured), json::Object{}));
    ready = loader.wait(2); REQUIRE(ready.size() == 2);
    REQUIRE(loader.service.reply("ui", next, token(ready.back().result), captured, answer(), 0));
    ready = loader.wait(); REQUIRE(ready.size() == 1); CHECK(ready[0].result.find("ok")->as_bool() == true);
}
TEST_CASE("plugin quick pick: stuck callbacks stop only their own host") {
    const test::TempDir dir;
    file(dir.path() / "ui/plugin.json", kManifest);
    file(dir.path() / "ui/main.lua", R"(b3ed.register_command('pick',function()
        b3ed.quick_pick({items={{id='a',label='A'}}},function() while true do pcall(function() while true do end end) end end)
    end))");
    Loader loader; const auto generation = loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    REQUIRE(loader.service.command("ui", "pick", {}, json::Object{}));
    auto ready = loader.wait(2); REQUIRE(ready.size() == 2);
    REQUIRE(loader.service.reply("ui", generation, token(ready.back().result), {}, answer(), 0));
    ready = loader.wait(); REQUIRE(ready.size() == 1); CHECK(ready[0].stopped);
    CHECK(ready[0].result.find("ok")->as_bool() == false);
}
