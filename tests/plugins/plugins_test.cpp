// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <array>
#include <chrono>
#include <fstream>
#include <condition_variable>
#include "plugins/runtime.hpp"
#include "plugins/selections.hpp"
#include "plugins/service.hpp"
#include "plugins/effects.hpp"
#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "tests/plugin_package.hpp"

using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;
namespace b3ed::embedded { extern const std::string_view lua_api_definitions; }
namespace {
std::string manifest_text(std::string id = "demo") {
    return "{\"api_version\":1,\"id\":\"" + id + R"(","name":"Demo","entry":"main.lua",
        "commands":[{"name":"hello","title":"Hello"}],"events":["document_saved"]})";
}
Manifest manifest(const std::filesystem::path& root, std::string id = "demo") {
    auto parsed = plugins::parse_manifest(manifest_text(std::move(id)));
    REQUIRE(parsed);
    parsed->root = root;
    return std::move(*parsed);
}
void file(const std::filesystem::path& root, std::string_view name, std::string_view text) {
    const auto path = root / fs::from_utf8(name);
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output << text;
}
json::Value request(std::string method, std::string name = "hello") {
    json::Object object;
    object.set("method", std::move(method)); object.set("name", std::move(name));
    json::Object context; context.set("text", "hello");
    object.set("context", std::move(context)); object.set("args", json::Object{});
    return object;
}
struct Loader {
    std::mutex mutex;
    std::condition_variable condition;
    Service service{[this] { const std::scoped_lock lock(mutex); condition.notify_all(); }};
    std::deque<Update> wait(std::size_t count = 1) {
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        std::deque<Update> result;
        while (result.size() < count && std::chrono::steady_clock::now() < deadline) {
            auto ready = service.take();
            for (auto& item : ready) result.push_back(std::move(item));
            if (result.size() >= count) break;
            std::unique_lock lock(mutex); condition.wait_for(lock, 10ms);
        }
        return result;
    }
};
constexpr auto kScript = R"(
local api = require("b3ed")
local count = 0
api.register_command("hello", function(ctx, args)
    count = count + 1
    api.status(tostring(count))
end)
api.on("document_saved", function(ctx) api.log("saved") end)
)";
}
TEST_CASE("plugins: manifests are strict and versioned") {
    const auto parsed = plugins::parse_manifest(manifest_text());
    REQUIRE(parsed);
    CHECK(command_id(*parsed, "hello") == "plugin.demo.hello");
    for (const auto text : {"{}", "[]", R"({"api_version":2})", R"({"api_version":1.0})"}) CHECK_FALSE(plugins::parse_manifest(text));
    for (const auto fields : {R"({"entry":"../main.lua"})", R"({"entry":"/main.lua"})", R"({"id":"bad/id"})",
        R"({"events":["keystroke"]})", R"({"dependencies":["demo"]})", R"({"unknown":true})"}) {
        auto value = json::parse(manifest_text()); const auto overrides = json::parse(fields);
        REQUIRE(value); REQUIRE(overrides);
        for (const auto& [key, item] : *overrides->as_object()) value->as_object()->set(key, item);
        CHECK_FALSE(plugins::parse_manifest(json::write(*value)));
    }
    CHECK_FALSE(plugins::parse_manifest(std::string(65537, ' ')));
}
TEST_CASE("plugins: LuaLS declarations track the host export names") {
    const test::TempDir dir;
    file(dir.path(), "api_definitions.lua", embedded::lua_api_definitions);
    file(dir.path(), "main.lua", R"lua(
local host = require('b3ed')
local definitions = require('api_definitions')
b3ed = host
local function check_exports(host_table, declared, prefix)
    for name, value in pairs(host_table) do
        if type(value) == 'function' then
            assert(type(declared[name]) == 'function', 'Missing LuaLS declaration: ' .. prefix .. name)
        end
    end
    for name, value in pairs(declared) do
        if type(value) == 'function' then
            assert(type(host_table[name]) == 'function', 'Unknown LuaLS declaration: ' .. prefix .. name)
        end
    end
end
assert(definitions.api_version == host.api_version, 'LuaLS API version differs from the host')
check_exports(host, definitions, 'b3ed.')
check_exports(host.json, definitions.json, 'b3ed.json.')
host.register_command('hello', function() end)
host.on('document_saved', function() end)
)lua");
    Runtime runtime(manifest(dir.path()));
    const auto activated = runtime.call(request("activate"));
    CHECK_MESSAGE(activated.find("ok")->as_bool() == true, json::write(activated));
}
TEST_CASE("plugins: declarative contributions do not require a Lua entry") {
    const auto pure = plugins::parse_manifest(R"({"api_version":1,"id":"assets","name":"Assets",
        "contributes":{"color_themes":[{"id":"ocean","name":"Ocean","path":"themes/ocean.json"}]}})");
    REQUIRE(pure); CHECK(pure->entry.empty()); REQUIRE(pure->contributions.size() == 1);
    CHECK(pure->contributions[0].kind == ResourceKind::ColorTheme);
    for (const auto field : {R"("commands":[{"name":"run","title":"Run"}])", R"("events":["startup"])",
        R"("contributes":{"unknown":[]})", R"("contributes":{"icon_themes":[{"id":"bad","name":"Bad","path":"../icons.json"}]})",
        R"("contributes":{"icon_themes":[{"id":"bad","name":"Bad","path":"icons.json","extra":true}]})",
        R"("contributes":{"color_themes":[{"id":"same","name":"A","path":"a.json"},{"id":"same","name":"B","path":"b.json"}]})"}) {
        CHECK_FALSE(plugins::parse_manifest(std::string(R"({"api_version":1,"id":"assets","name":"Assets",)") + field + "}"));
    }
}
TEST_CASE("plugins: resource catalogs are bounded immutable snapshots scoped to enabled owners") {
    const test::TempDir dir;
    const auto root = dir.path() / "assets";
    file(root, "plugin.json", R"({"api_version":1,"id":"assets","name":"Assets",
        "contributes":{"color_themes":[{"id":"ocean","name":"Ocean","path":"ocean.json"}],
                       "icon_themes":[{"id":"icons","name":"Icons","path":"missing.json"}]}})");
    file(root, "ocean.json", R"({"base":"light"})");
    const auto first = discover(dir.path(), {});
    REQUIRE(first.resources.size() == 1); CHECK_FALSE(first.diagnostics.empty());
    const auto* resource = first.resource("plugin:assets/ocean", ResourceKind::ColorTheme); REQUIRE(resource);
    CHECK(resource->label == "Assets: Ocean");
    CHECK_FALSE(first.resource("plugin:assets/ocean", ResourceKind::IconTheme));
    file(root, "ocean.json", R"({"base":"dark"})");
    CHECK(resource->text == R"({"base":"light"})");
    CHECK(discover(dir.path(), {"assets"}).resources.empty());
    CHECK(discover(dir.path(), {}).resources[0].text == R"({"base":"dark"})");
}
TEST_CASE("plugins: contribution source budget limits total retained JSON") {
    const test::TempDir dir;
    json::Array themes;
    const auto text = std::string(R"({"value":")") + std::string(250000, 'x') + R"("})";
    for (int i = 0; i < 18; ++i) {
        const auto id = "theme" + std::to_string(i);
        json::Object entry; entry.set("id", id); entry.set("name", id); entry.set("path", id + ".json");
        themes.emplace_back(std::move(entry));
        file(dir.path() / "assets", id + ".json", text);
    }
    json::Object contributes; contributes.set("color_themes", std::move(themes));
    json::Object root; root.set("api_version", 1); root.set("id", "assets"); root.set("name", "Assets"); root.set("contributes", std::move(contributes));
    file(dir.path() / "assets", "plugin.json", json::write(root));
    const auto catalog = discover(dir.path(), {});
    CHECK(catalog.resources.size() == 16); CHECK(catalog.diagnostics.size() == 2);
}
TEST_CASE("plugins: resource reads reject escapes and enforce limits") {
    const test::TempDir dir;
    file(dir.path(), "main.lua", "return true");
    CHECK(read_resource(dir.path(), "main.lua"));
    CHECK_FALSE(read_resource(dir.path(), "../main.lua"));
    CHECK_FALSE(read_resource(dir.path(), "main.lua", 1));
    file(dir.path(), "bad.lua", std::string("\xFF"));
    CHECK_FALSE(read_resource(dir.path(), "bad.lua"));
    std::filesystem::create_directory(dir.path() / "child");
    std::error_code error;
    std::filesystem::create_symlink(dir.path() / "main.lua", dir.path() / "child/escape.lua", error);
    if (!error) CHECK_FALSE(read_resource(dir.path() / "child", "escape.lua"));
}
TEST_CASE("plugins: discovery orders dependencies and isolates broken components") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", manifest_text("base"));
    auto dependent = json::parse(manifest_text("consumer")); REQUIRE(dependent);
    dependent->as_object()->set("dependencies", json::Array{"base"});
    file(dir.path() / "b", "plugin.json", json::write(*dependent));
    file(dir.path() / "c", "plugin.json", "bad");
    const auto catalog = discover(dir.path(), {});
    REQUIRE(catalog.plugins.size() == 2);
    CHECK(catalog.plugins[0].id == "base"); CHECK(catalog.plugins[1].id == "consumer");
    CHECK_FALSE(catalog.diagnostics.empty());
    CHECK(discover(dir.path(), {"base"}).plugins.empty());
    file(dir.path() / "d", "plugin.json", manifest_text("base"));
    CHECK(discover(dir.path(), {}).plugins.empty());
}
TEST_CASE("plugins: discovery rejects dependency cycles") {
    const test::TempDir dir;
    for (const auto id : {"alpha", "beta"}) {
        auto value = json::parse(manifest_text(id)); REQUIRE(value);
        value->as_object()->set("dependencies", json::Array{id == std::string_view("alpha") ? "beta" : "alpha"});
        file(dir.path() / id, "plugin.json", json::write(*value));
    }
    const auto catalog = discover(dir.path(), {});
    CHECK(catalog.plugins.empty()); CHECK_FALSE(catalog.diagnostics.empty());
}
TEST_CASE("plugins: ambiguous qualified command namespaces reject both owners") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", manifest_text("demo.extra"));
    auto other = json::parse(manifest_text("demo")); REQUIRE(other);
    other->as_object()->find("commands")->as_array()->front().as_object()->set("name", "extra.hello");
    file(dir.path() / "b", "plugin.json", json::write(*other));
    const auto catalog = discover(dir.path(), {});
    CHECK(catalog.plugins.empty()); CHECK(catalog.diagnostics.size() == 2);
}
TEST_CASE("plugins: Lua state is private and callbacks keep module state") {
    const test::TempDir dir; file(dir.path(), "main.lua", kScript);
    Runtime first(manifest(dir.path())), second(manifest(dir.path()));
    REQUIRE(first.call(request("activate")).find("ok")->as_bool() == true);
    REQUIRE(second.call(request("activate")).find("ok")->as_bool() == true);
    const auto a = plan_effects(first.call(request("command")), "hello");
    const auto b = plan_effects(first.call(request("command")), "hello");
    const auto c = plan_effects(second.call(request("command")), "hello");
    REQUIRE(a); REQUIRE(b); REQUIRE(c);
    CHECK(a->status == "1"); CHECK(b->status == "2"); CHECK(c->status == "1");
    const auto event = plan_effects(first.call(request("event", "document_saved")), "");
    REQUIRE(event); CHECK(event->logs == std::vector<std::string>{"saved"});
}
TEST_CASE("plugins: local require caches modules and has no ambient OS or C loader") {
    const test::TempDir dir;
    file(dir.path(), "lib/helper.lua", "return {value=41}");
    file(dir.path(), "main.lua", R"(
        assert(io == nil and os == nil and debug == nil and package == nil and loadfile == nil and dofile == nil and load == nil)
        local api = require('b3ed')
        local a = require('lib.helper')
        local b = require('lib.helper')
        assert(a == b and api.api_version == 1)
        assert(require('string') == string and require('math') == math and require('utf8') == utf8)
        api.register_command('hello', function() api.status(tostring(a.value+1)) end)
        api.on('document_saved', function() end)
    )");
    Runtime runtime(manifest(dir.path()));
    REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
    const auto result = plan_effects(runtime.call(request("command")), ""); REQUIRE(result);
    CHECK(result->status == "42");
}
TEST_CASE("plugins: callback errors discard effects and leave other handlers usable") {
    const test::TempDir dir;
    file(dir.path(), "main.lua", R"(
        b3ed.register_command('hello', function()
            b3ed.edit({{start=0,finish=1,text='X'}})
            error('failed after edit')
        end)
        b3ed.on('document_saved', function() b3ed.status('alive') end)
    )");
    Runtime runtime(manifest(dir.path()));
    REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
    const auto failed = runtime.call(request("command"));
    CHECK(failed.find("ok")->as_bool() == false); CHECK_FALSE(failed.find("effects"));
    const auto next = plan_effects(runtime.call(request("event", "document_saved")), ""); REQUIRE(next);
    CHECK(next->status == "alive");
}
TEST_CASE("plugins: missing, undeclared and cyclic module handlers reject activation") {
    const test::TempDir dir;
    for (const auto script : {"", "b3ed.register_command('unknown',function() end)", "require('../escape')"}) {
        file(dir.path(), "main.lua", script);
        Runtime runtime(manifest(dir.path()));
        CHECK(runtime.call(request("activate")).find("ok")->as_bool() == false);
    }
    file(dir.path(), "a.lua", "require('b')"); file(dir.path(), "b.lua", "require('a')");
    file(dir.path(), "main.lua", "require('a')");
    Runtime runtime(manifest(dir.path()));
    CHECK(runtime.call(request("activate")).find("ok")->as_bool() == false);
}
TEST_CASE("plugins: memory and instruction budgets produce fatal failures") {
    const test::TempDir dir;
    for (const auto body : {"local text = string.rep('x', 32*1024*1024)", "while true do end"}) {
        file(dir.path(), "main.lua", "b3ed.register_command('hello', function() " + std::string(body) +
            " end) b3ed.on('document_saved', function() end)");
        Runtime runtime(manifest(dir.path()));
        REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
        const auto failed = runtime.call(request("command"));
        CHECK(failed.find("ok")->as_bool() == false); CHECK(failed.find("fatal")->as_bool() == true);
    }
}
TEST_CASE("plugins: effects validate UTF-8, ranges, ordering and command arguments") {
    for (const auto value : {
        R"({"ok":true,"effects":[{"type":"edit","edits":[{"start":1,"finish":2,"text":"x"}]}]})",
        R"({"ok":true,"effects":[{"type":"edit","edits":[{"start":0,"finish":99,"text":"x"}]}]})",
        R"({"ok":true,"effects":[{"type":"edit","edits":[{"start":0,"finish":2,"text":"x"},{"start":0,"finish":0,"text":"y"}]}]})",
        R"({"ok":true,"effects":[{"type":"command","name":"editor.insert","args":[]}]})"}) {
        const auto parsed = json::parse(value); REQUIRE(parsed);
        CHECK_FALSE(plan_effects(*parsed, "é"));
    }
    const auto valid = json::parse(R"({"ok":true,"effects":[{"type":"edit","edits":[{"start":2,"finish":3,"text":"b"},{"start":0,"finish":2,"text":"a"}]}]})");
    REQUIRE(valid);
    const auto plan = plan_effects(*valid, "éx"); REQUIRE(plan);
    REQUIRE(plan->edits.size() == 2); CHECK(plan->edits[0].range.start == 0);
}
TEST_CASE("plugins: process service activates lazily and survives a faulty sibling") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", manifest_text("good")); file(dir.path() / "a", "main.lua", kScript);
    file(dir.path() / "b", "plugin.json", manifest_text("bad"));
    file(dir.path() / "b", "main.lua", "while true do pcall(function() while true do end end) end");
    Loader loader;
    const auto generation = loader.service.reload(dir.path(), {});
    auto ready = loader.wait(); REQUIRE(ready.size() == 1); REQUIRE(ready[0].catalog);
    CHECK(ready[0].catalog->plugins.size() == 2);
    REQUIRE(loader.service.command("bad", "hello", {}, json::Object{}));
    REQUIRE(loader.service.command("good", "hello", {}, json::Object{}));
    ready = loader.wait(3); REQUIRE(ready.size() == 3);
    CHECK(ready[0].result.find("ok")->as_bool() == false);
    CHECK(ready.back().plugin == "good"); CHECK(ready.back().generation == generation);
    const auto plan = plan_effects(ready.back().result, ""); REQUIRE(plan); CHECK(plan->status == "1");
    CHECK_FALSE(loader.service.event("startup", {}, 9));
    file(dir.path() / "b", "main.lua", kScript);
    const auto next = loader.service.reload(dir.path(), {});
    ready = loader.wait(); REQUIRE(ready.size() == 1); CHECK(ready[0].generation == next);
    REQUIRE(loader.service.command("bad", "hello", {}, json::Object{}));
    ready = loader.wait(2); REQUIRE(ready.size() == 2); CHECK(ready.back().result.find("ok")->as_bool() == true);
}
TEST_CASE("plugins: reload cancels a stuck process and drops stale generations") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", manifest_text());
    file(dir.path() / "a", "main.lua", R"(
        b3ed.register_command('hello',function() while true do pcall(function() while true do end end) end end)
        b3ed.on('document_saved',function() end)
    )");
    Loader loader; loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    REQUIRE(loader.service.command("demo", "hello", {}, json::Object{}));
    const auto activation = loader.wait(); REQUIRE(activation.size() == 1);
    CHECK(activation[0].result.find("ok")->as_bool() == true);
    const auto started = std::chrono::steady_clock::now();
    const auto next = loader.service.reload({}, {});
    const auto ready = loader.wait(); REQUIRE(ready.size() == 1); CHECK(ready[0].generation == next); REQUIRE(ready[0].catalog);
    CHECK(ready[0].catalog->plugins.empty());
    CHECK(std::chrono::steady_clock::now() - started < 1s);
}
TEST_CASE("plugins: optional Markdown package uses normal host activation and reload") {
    const test::TempDir dir;
    Loader loader;
    const auto reload = [&](const std::vector<std::string>& disabled) {
        const auto generation = loader.service.reload(dir.path(), disabled);
        auto ready = loader.wait(); REQUIRE(ready.size() == 1); REQUIRE(ready.front().catalog);
        CHECK(ready.front().generation == generation);
        return ready.front().catalog;
    };
    CHECK(reload({})->plugins.empty());
    const auto root = dir.path() / "markdown";
    std::filesystem::copy(test::plugin_package_path("markdown"), root, std::filesystem::copy_options::recursive);
    REQUIRE(reload({})->plugins.size() == 1);
    const PieceTree document("hello");
    const SelectionSet selections({Selection::range(0, 5)}, 0);
    const auto format = [&] {
        Context context; context.text = document.snapshot();
        auto& metadata = *context.metadata.as_object();
        metadata.set("buffer", 1); metadata.set("version", 1); metadata.set("path", "notes.md");
        metadata.set("language", "plain"); metadata.set("read_only", false);
        set_selection_context(metadata, &selections);
        REQUIRE(loader.service.command("markdown", "bold", std::move(context), json::Object{}));
        const auto ready = loader.wait(2); REQUIRE(ready.size() == 2);
        const auto plan = plan_document_effects(ready.back().result, ready.back().context); REQUIRE(plan);
        REQUIRE(plan->edits.size() == 1); CHECK(plan->edits.front().text == "**hello**");
    };
    format();
    CHECK(reload({"markdown"})->plugins.empty());
    REQUIRE(reload({})->plugins.size() == 1);
    format();
    std::filesystem::remove_all(root);
    CHECK(reload({})->plugins.empty());
}
TEST_CASE("plugins: JSON bridge rejects cycles, sparse arrays and amplified strings") {
    const test::TempDir dir;
    for (const auto body : {
        "local a={} a.self=a b3ed.run_command('editor.insert',a)",
        "b3ed.run_command('editor.insert',{[1]='x',[3]='y'})",
        "b3ed.run_command('editor.insert',{text=0/0})",
        "b3ed.run_command('editor.insert',{text=function() end})",
        "local s=string.rep('x',700000) b3ed.run_command('editor.insert',{a=s,b=s})"}) {
        file(dir.path(), "main.lua", "b3ed.register_command('hello',function() " + std::string(body) +
            " end) b3ed.on('document_saved',function() b3ed.status('alive') end)");
        Runtime runtime(manifest(dir.path()));
        REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
        CHECK(runtime.call(request("command")).find("ok")->as_bool() == false);
        CHECK(runtime.call(request("event", "document_saved")).find("ok")->as_bool() == true);
    }
}
TEST_CASE("plugins: failed dependencies prevent activation of consumers") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", manifest_text("base"));
    file(dir.path() / "a", "main.lua", "error('dependency failed')");
    auto dependent = json::parse(manifest_text("consumer")); REQUIRE(dependent);
    dependent->as_object()->set("dependencies", json::Array{"base"});
    file(dir.path() / "b", "plugin.json", json::write(*dependent));
    file(dir.path() / "b", "main.lua", kScript);
    Loader loader; loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    REQUIRE(loader.service.command("consumer", "hello", {}, json::Object{}));
    const auto ready = loader.wait(2); REQUIRE(ready.size() == 2);
    CHECK(ready[0].plugin == "base");
    CHECK(ready[1].plugin == "consumer");
    for (const auto& update : ready) {
        CHECK(update.stopped);
        CHECK(update.result.find("ok")->as_bool() == false);
        CHECK(update.result.find("error")->as_string()->find("dependency failed") != std::string::npos);
    }
}
TEST_CASE("plugins: failed nested activation reports every affected owner and preserves siblings") {
    const test::TempDir dir;
    file(dir.path() / "base", "plugin.json", manifest_text("base"));
    file(dir.path() / "base", "main.lua", "error('nested dependency failed')");
    for (const auto& [id, dependency] : {std::pair{"middle", "base"}, std::pair{"consumer", "middle"}}) {
        auto value = json::parse(manifest_text(id)); REQUIRE(value);
        value->as_object()->set("dependencies", json::Array{dependency});
        file(dir.path() / id, "plugin.json", json::write(*value));
        file(dir.path() / id, "main.lua", kScript);
    }
    file(dir.path() / "sibling", "plugin.json", manifest_text("sibling"));
    file(dir.path() / "sibling", "main.lua", kScript);
    Loader loader; loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    REQUIRE(loader.service.command("consumer", "hello", {}, json::Object{}));
    const auto stopped = loader.wait(3); REQUIRE(stopped.size() == 3);
    constexpr std::array expected{"base", "middle", "consumer"};
    for (std::size_t i = 0; i < stopped.size(); ++i) {
        CHECK(stopped[i].stopped);
        CHECK(stopped[i].plugin == expected[i]);
    }
    REQUIRE(loader.service.command("sibling", "hello", {}, json::Object{}));
    const auto ready = loader.wait(2); REQUIRE(ready.size() == 2);
    for (const auto& update : ready) { CHECK(update.plugin == "sibling"); CHECK_FALSE(update.stopped); }
    CHECK(ready.back().result.find("ok")->as_bool() == true);
}
TEST_CASE("plugins: code can depend on declarative packages without starting a data host") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", R"({"api_version":1,"id":"assets","name":"Assets"})");
    auto dependent = json::parse(manifest_text("consumer")); REQUIRE(dependent);
    dependent->as_object()->set("dependencies", json::Array{"assets"});
    file(dir.path() / "b", "plugin.json", json::write(*dependent)); file(dir.path() / "b", "main.lua", kScript);
    Loader loader; loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    REQUIRE(loader.service.command("consumer", "hello", {}, json::Object{}));
    const auto ready = loader.wait(2); REQUIRE(ready.size() == 2);
    CHECK(ready[0].plugin == "consumer"); CHECK(ready[1].plugin == "consumer");
    CHECK(ready[1].result.find("ok")->as_bool() == true);
    REQUIRE(loader.service.command("assets", "missing", {}, json::Object{}));
    const auto invalid = loader.wait(); REQUIRE(invalid.size() == 1);
    CHECK(invalid[0].result.find("ok")->as_bool() == false);
}
TEST_CASE("plugins: worker reads immutable snapshots and bounds document payloads") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", manifest_text()); file(dir.path() / "a", "main.lua", kScript);
    Loader loader; loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    PieceTree live("original");
    Context captured; captured.text = live.snapshot(); captured.metadata.as_object()->set("read_only", false);
    REQUIRE(loader.service.command("demo", "hello", std::move(captured), json::Object{}));
    live.insert(0, "changed ");
    auto ready = loader.wait(2); REQUIRE(ready.size() == 2);
    REQUIRE(ready.back().context.find("text"));
    CHECK(*ready.back().context.find("text")->as_string() == "original");
    CHECK(*ready.back().context.find("text_status")->as_string() == "full");
    CHECK(ready.back().context.find("read_only")->as_bool() == false);
    const PieceTree invalid("\xFF");
    Context context; context.text = invalid.snapshot(); context.metadata.as_object()->set("read_only", false);
    REQUIRE(loader.service.command("demo", "hello", std::move(context), json::Object{}));
    ready = loader.wait(); REQUIRE(ready.size() == 1);
    CHECK_FALSE(ready[0].context.find("text"));
    CHECK(*ready[0].context.find("text_status")->as_string() == "invalid_utf8");
    CHECK(ready[0].context.find("read_only")->as_bool() == false);
}
TEST_CASE("plugins: oversized snapshots expose bounded UTF-8 fragments and restrict edit effects") {
    const test::TempDir dir;
    file(dir.path() / "a", "plugin.json", manifest_text());
    file(dir.path() / "a", "main.lua", R"lua(
b3ed.register_command('hello', function(ctx, args)
    assert(ctx.text_status == 'too_large' and not ctx.read_only and ctx.text == nil)
    assert(ctx.selections[1].text == nil and ctx.selections[2].text == nil)
    assert(#ctx.selections[3].text == 65529)
    assert(ctx.selections[4].text == 'é🙂' and ctx.selections[5].text == '')
    assert(ctx.selections[6].text == nil)
    b3ed.edit({{start=args.start, finish=args.finish, text='replacement'}})
end)
b3ed.on('document_saved', function() end)
)lua");
    Loader loader; loader.service.reload(dir.path(), {}); REQUIRE(loader.wait().size() == 1);
    constexpr int offset = (1U << 20U) + 1U;
    constexpr std::size_t budget = 64U * 1024U;
    constexpr std::size_t sample = 4 + budget + 1;
    auto content = std::string(offset, 'x') + "é🙂\n end";
    content[1] = '\xff';
    PieceTree live(content);
    const SelectionSet selections({Selection::range(1, 2), Selection::range(3, 3 + budget + 1),
                                   Selection::range(sample + 1, sample + 1 + budget - 7),
                                   Selection::range(offset + 6, offset), Selection::caret(offset + 7),
                                   Selection::range(offset + 8, offset + 11)}, 3);
    Context context; context.text = live.snapshot(); context.metadata.as_object()->set("read_only", false);
    set_selection_context(*context.metadata.as_object(), &selections);
    json::Object args; args.set("start", offset); args.set("finish", offset + 6);
    REQUIRE(loader.service.command("demo", "hello", std::move(context), std::move(args)));
    live.insert(offset, "live ");
    const auto ready = loader.wait(2); REQUIRE(ready.size() == 2);
    const auto& update = ready.back();
    CAPTURE(json::write(update.result));
    const auto plan = plan_document_effects(update.result, update.context);
    REQUIRE(plan);
    REQUIRE(plan->edits.size() == 1);
    CHECK(plan->edits.front().range.start == offset);
    const auto validate = [&](int start, int finish) {
        auto result = update.result;
        auto& effect = result.as_object()->find("effects")->as_array()->front();
        auto& edit = effect.as_object()->find("edits")->as_array()->front();
        edit.as_object()->set("start", start); edit.as_object()->set("finish", finish);
        return plan_document_effects(result, update.context);
    };
    CHECK_FALSE(validate(offset + 1, offset + 6));
    CHECK_FALSE(validate(offset + 6, offset + 7));
    CHECK_FALSE(validate(0, 1));
    CHECK(validate(offset + 7, offset + 7));
}
