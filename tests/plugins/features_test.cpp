// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Требования проверяются до запуска скрипта, реестр един для манифеста и Lua.
#include <doctest/doctest.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <set>
#include <thread>
#include "plugins/features.hpp"
#include "plugins/validation.hpp"
#include "plugins/manifest.hpp"
#include "plugins/runtime.hpp"
#include "plugins/service.hpp"
#include "plugins/effects.hpp"
#include "platform/fs.hpp"
#include "tests/temp_dir.hpp"
#include "tests/source_path.hpp"
using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;
namespace {
constexpr auto kManifest = R"({"api_version":1,"id":"features","name":"Features","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})";
json::Value request(std::string method) {
    json::Object value; value.set("method", std::move(method)); value.set("name", "test");
    json::Object context; context.set("buffer", 1); context.set("text", "source");
    value.set("context", std::move(context)); value.set("args", json::Object{}); return value;
}
void write(const std::filesystem::path& root, std::string_view name, std::string_view text) {
    std::filesystem::create_directories(root); std::ofstream(root / fs::from_utf8(name)) << text;
}
json::Value parsed(std::string_view text) {
    const auto value = json::parse(text); REQUIRE(value); return *value;
}
json::Value with_required(json::Value required) {
    auto value = parsed(kManifest); value.as_object()->set("requires_features", std::move(required)); return value;
}
json::Value run(std::string_view script) {
    test::TempDir dir; write(dir.path(), "main.lua", script);
    auto manifest = parse_manifest(kManifest); REQUIRE(manifest); manifest->root = dir.path(); Runtime runtime(std::move(*manifest));
    const auto activated = runtime.call(request("activate")); REQUIRE_MESSAGE(activated.find("ok")->as_bool() == true, json::write(activated));
    return runtime.call(request("command"));
}
}

TEST_CASE("plugin features: registry has unique sorted identifiers and exact queries") {
    std::set<std::string_view> ids;
    for (const auto& feature : available_features()) {
        CHECK(valid_id(feature.id)); CHECK_FALSE(feature.description.empty());
        CHECK(ids.insert(feature.id).second); CHECK(has_feature(feature.id));
    }
    CHECK(std::ranges::is_sorted(available_features(), {}, &Feature::id));
    CHECK(has_feature("json")); CHECK(has_feature("ui.forms"));
    CHECK_FALSE(has_feature("files")); CHECK_FALSE(has_feature("ui")); CHECK_FALSE(has_feature("future.feature"));
    for (const auto* bad : {"", "JSON", "http/request", "a b", "язык"}) CHECK_FALSE(valid_id(bad));
    CHECK_FALSE(valid_id(std::string(81, 'a'))); CHECK(valid_id(std::string(80, 'a')));
}

TEST_CASE("plugin features: manifests validate requirements before accepting a package") {
    CHECK(parse_manifest(kManifest)); CHECK(parse_manifest(json::write(with_required(json::Array{}))));
    const auto accepted = parse_manifest(json::write(with_required(json::Array{"json", "ui.forms"}))); REQUIRE(accepted);
    CHECK(accepted->requires_features == std::vector<std::string>{"json", "ui.forms"});
    for (const auto& bad : {json::Value{}, json::Value("json"), json::Value(json::Object{}), json::Value(json::Array{1}),
            json::Value(json::Array{""}), json::Value(json::Array{"JSON"}), json::Value(json::Array{"json", "json"})})
        CHECK_FALSE(parse_manifest(json::write(with_required(bad))));
    CHECK_FALSE(parse_manifest(json::write(with_required(json::Array(33, "json")))));
    CHECK_FALSE(parse_manifest(R"({"api_version":1,"id":"duplicate","name":"Duplicate",
        "requires_features":["future.required"],"requires_features":["json"]})"));
    CHECK_FALSE(parse_manifest(R"({"api_version":1,"id":"duplicate","name":"Duplicate",
        "requires_features":["future.required"],"\u0072equires_features":["json"]})"));
    const auto unavailable = parse_manifest(json::write(with_required(json::Array{"future.one", "json", "future.two"})));
    REQUIRE_FALSE(unavailable);
    CHECK(unavailable.error().message == "features: Required API features unavailable: future.one, future.two");
}

TEST_CASE("plugin features: unsupported packages contribute nothing and block their dependents") {
    test::TempDir dir;
    auto unsupported = with_required(json::Array{"future.ui"});
    unsupported.as_object()->set("contributes", parsed(R"({"color_themes":[{"id":"bad","name":"Bad","path":"unread.json"}]})"));
    write(dir.path() / "unsupported", "plugin.json", json::write(unsupported));
    auto dependent = parsed(kManifest); dependent.as_object()->set("id", "dependent");
    dependent.as_object()->set("dependencies", json::Array{"features"});
    write(dir.path() / "dependent", "plugin.json", json::write(dependent));
    dependent.as_object()->set("id", "transitive"); dependent.as_object()->set("dependencies", json::Array{"dependent"});
    write(dir.path() / "transitive", "plugin.json", json::write(dependent));
    write(dir.path() / "healthy", "plugin.json", R"({"api_version":1,"id":"healthy","name":"Healthy","requires_features":["resources.color_themes"]})");
    const auto catalog = discover(dir.path(), {});
    REQUIRE(catalog.plugins.size() == 1); CHECK(catalog.plugins.front().id == "healthy"); CHECK(catalog.resources.empty());
    REQUIRE(catalog.diagnostics.size() == 3);
    CHECK(std::ranges::any_of(catalog.diagnostics, [](const auto& line) { return line.find("future.ui") != std::string::npos; }));
    CHECK(std::ranges::any_of(catalog.diagnostics, [](const auto& line) { return line.starts_with("dependent:"); }));
    CHECK(std::ranges::any_of(catalog.diagnostics, [](const auto& line) { return line.starts_with("transitive:"); }));
}

TEST_CASE("plugin features: Lua gets a fresh snapshot and query validation is recoverable") {
    const auto result = run(R"(
local api=require('b3ed')
assert(api.has_feature('json') and api.has_feature('ui.forms'))
local initial=api.features();assert(api.json.type(initial)=='array')
initial[1]='future.fake';initial[#initial+1]='future.extra'
api.register_command('test',function()
    local list=api.features();assert(api.json.type(list)=='array')
    for index,id in ipairs(list) do
        assert(api.has_feature(id));if index>1 then assert(list[index-1]<id) end
    end
    assert(not api.has_feature('future.fake') and not api.has_feature('ui'))
    for _,bad in ipairs({'','JSON','x/y',string.rep('a',81),false,17}) do assert(not pcall(api.has_feature,bad)) end
    assert(not pcall(api.has_feature,nil))
    api.run_command('test.features',{version=api.api_version,ids=list})
end)
)");
    const auto plan = plan_effects(result, ""); REQUIRE_MESSAGE(plan, json::write(result)); REQUIRE(plan->commands.size() == 1);
    const auto* version = plan->commands.front().args.find("version"); REQUIRE(version); CHECK(version->as_integer() == kApiVersion);
    const auto* ids = plan->commands.front().args.find("ids"); REQUIRE(ids); REQUIRE(ids->as_array());
    REQUIRE(ids->as_array()->size() == available_features().size());
    for (std::size_t i = 0; i < ids->as_array()->size(); ++i) {
        const auto* id = ids->as_array()->at(i).as_string(); REQUIRE(id); CHECK(*id == available_features()[i].id);
    }
}

TEST_CASE("plugin features: manually constructed runtimes reject requirements before reading Lua") {
    test::TempDir dir; auto manifest = parse_manifest(kManifest); REQUIRE(manifest);
    manifest->root = dir.path(); manifest->requires_features = {"future.feature"};
    // Entry отсутствует: ошибка требования должна появиться раньше файловой ошибки.
    Runtime runtime(std::move(*manifest)); const auto result = runtime.call(request("activate"));
    CHECK(result.find("ok")->as_bool() == false); CHECK(result.find("fatal")->as_bool() == true);
    CHECK(*result.find("error")->as_string() == "Required API features unavailable: future.feature");
}

TEST_CASE("plugin features: all shipped examples declare supported requirements") {
    const auto examples = test::source_path("examples/plugins");
    for (const auto& entry : std::filesystem::directory_iterator(examples)) {
        if (!entry.is_directory()) continue;
        const auto text = read_resource(entry.path(), "plugin.json"); REQUIRE(text);
        const auto manifest = parse_manifest(*text);
#if !B3ED_WITH_TOOLS
        if (entry.path().filename() == "b3script") {
            REQUIRE_FALSE(manifest);
            CHECK(manifest.error().message.find("native tools") != std::string::npos);
            continue;
        }
#endif
        REQUIRE_MESSAGE(manifest, fs::to_utf8(entry.path()));
        CHECK_FALSE(manifest->requires_features.empty()); CHECK(check_required_features(manifest->requires_features));
    }
}

TEST_CASE("plugin features: requirements and queries work in the separate host across task resumes") {
    test::TempDir dir;
    write(dir.path() / "accepted", "plugin.json", json::write(with_required(json::Array{"json", "tasks"})));
    write(dir.path() / "accepted", "main.lua", R"(
local api=b3ed
assert(api.has_feature('json'))
api.register_command('test',function()
    api.start_task({id='probe'},function()
        assert(api.has_feature('tasks'));api.task_yield();return api.features()
    end,function(_,answer)
        assert(answer.ok and api.json.type(answer.value)=='array')
        for _,id in ipairs(answer.value) do assert(api.has_feature(id)) end
        api.status('features complete')
    end)
end)
)");
    auto unavailable = with_required(json::Array{"future.host"}); unavailable.as_object()->set("id", "unavailable");
    write(dir.path() / "unavailable", "plugin.json", json::write(unavailable));
    write(dir.path() / "unavailable", "main.lua", "while true do end");
    Service service([] {}); service.reload(dir.path(), {});
    const auto wait = [&](const auto& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (std::chrono::steady_clock::now() < deadline) {
            for (const auto& update : service.take()) { REQUIRE_FALSE(update.stopped); if (predicate(update)) return true; }
            std::this_thread::sleep_for(5ms);
        }
        return false;
    };
    REQUIRE(wait([](const auto& update) {
        if (!update.catalog) return false;
        REQUIRE(update.catalog->plugins.size() == 1); CHECK(update.catalog->plugins.front().id == "features");
        CHECK(std::ranges::any_of(update.catalog->diagnostics, [](const auto& line) { return line.find("future.host") != std::string::npos; })); return true;
    }));
    Context context; context.metadata = *request("command").find("context");
    REQUIRE(service.command("features", "test", context, json::Object{}));
    REQUIRE(wait([](const auto& update) { const auto plan = plan_effects(update.result, "source"); return plan && plan->status == "features complete"; }));
}
