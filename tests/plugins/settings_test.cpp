// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <limits>
#include "plugins/settings.hpp"
#include "plugins/service.hpp"
#include "plugins/effects.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;
namespace {
json::Value parse(std::string_view text) { auto result = json::parse(text); REQUIRE(result); return *result; }
Manifest settings_manifest() {
    auto result = parse_manifest(R"({"api_version":1,"id":"demo","name":"Demo","entry":"main.lua",
      "activation_languages":["cpp"],"events":["startup","document_opened","document_saved"],
      "commands":[{"name":"test","title":"Test"}],"contributes":{"settings":[
        {"id":"size","default":4,"min":1,"max":16},
        {"id":"label","default":"initial","scope":"window"},
        {"id":"tool","default":"safe","scope":"application"},
        {"id":"mode","default":"one","choices":["one","two"]},
        {"id":"data","default":{"a":1}},{"id":"items","default":["a"]}]}})");
    REQUIRE(result); return *result;
}
Context context(std::string language = "cpp") {
    Context result;
    result.metadata = parse(R"({"buffer":1,"version":0,"text":"source","language":"cpp"})");
    result.metadata.as_object()->set("language", std::move(language));
    return result;
}
std::string status(const Update& update) {
    const auto plan = plan_effects(update.result, "source"); return plan ? plan->status : "";
}
struct Loader {
    test::TempDir dir;
    std::mutex mutex;
    std::condition_variable condition;
    Service service{[this] { const std::scoped_lock lock(mutex); condition.notify_all(); }};
    std::vector<Update> seen;
    void install(Manifest manifest, std::string_view script) {
        const auto root = dir.path() / manifest.id; std::filesystem::create_directories(root);
        auto source = parse(manifest.source);
        if (!manifest.activation_languages) source.as_object()->erase("activation_languages");
        else {
            json::Array languages; for (const auto& language : *manifest.activation_languages) languages.emplace_back(language);
            source.as_object()->set("activation_languages", std::move(languages));
        }
        source.as_object()->set("id", manifest.id);
        std::ofstream(root / "plugin.json") << json::write(source);
        std::ofstream(root / "main.lua") << script;
    }
    bool wait(const std::function<bool(const Update&)>& predicate) {
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (std::chrono::steady_clock::now() < deadline) {
            auto ready = service.take(); bool found = false;
            for (auto& update : ready) { found = predicate(update) || found; seen.push_back(std::move(update)); }
            if (found) return true;
            std::unique_lock lock(mutex); condition.wait_for(lock, 10ms);
        }
        return false;
    }
    void load() { service.reload(dir.path(), {}); REQUIRE(wait([](const auto& update) { return update.catalog != nullptr; })); }
    void barrier() {
        REQUIRE(service.command("sentinel", "test", context(), json::Object{}));
        REQUIRE(wait([](const auto& update) { return status(update) == "barrier"; }));
    }
    bool has(std::string_view text) const { return std::ranges::any_of(seen, [&](const auto& update) { return status(update) == text; }); }
};
constexpr auto kScript = R"(
local n=0
b3ed.on('startup',function(ctx) n=n+1;b3ed.status('startup:'..ctx.language..':'..ctx.settings.size) end)
b3ed.on('document_opened',function(ctx) b3ed.status('opened:'..n..':'..ctx.language) end)
b3ed.on('document_saved',function(ctx) b3ed.status('saved:'..n..':'..ctx.language) end)
b3ed.register_command('test',function(ctx) b3ed.status('command:'..n..':'..ctx.settings.size) end)
)";
void sentinel(Loader& loader) {
    auto manifest = settings_manifest(); manifest.id = "sentinel"; manifest.activation_languages.reset();
    loader.install(manifest, R"(
b3ed.on('startup',function() end)
b3ed.on('document_opened',function() end)
b3ed.on('document_saved',function() end)
b3ed.register_command('test',function() b3ed.status('barrier') end)
)");
}
}  // namespace
TEST_CASE("plugin settings: strict declarations and activation languages") {
    const auto manifest = settings_manifest();
    REQUIRE(manifest.settings.size() == 6); REQUIRE(manifest.activation_languages);
    CHECK(manifest.settings[0].per_language); CHECK(manifest.settings[2].user_only);
    for (const auto text : {R"([{"id":"x","default":null}])", R"([{"id":"x","default":1,"min":2}])",
        R"([{"id":"x","default":1,"scope":"other"}])", R"([{"id":"x","default":1,"choices":["one"]}])",
        R"([{"id":"x","default":"bad","choices":["one"]}])", R"([{"id":"x","default":1,"min":3,"max":2}])",
        R"([{"id":"x","default":1,"other":true}])", R"([{"id":"x","default":1},{"id":"x","default":2}])",
        R"([{"id":"bad/id","default":1}])"}) CHECK_FALSE(parse_settings(parse(text)));
    for (const auto text : {R"(["cpp","cpp"])", R"(["bad/id"])", R"("cpp")"}) {
        auto source = parse(manifest.source); source.as_object()->set("activation_languages", parse(text));
        CHECK_FALSE(parse_manifest(json::write(source)));
    }
    auto source = parse(manifest.source); source.as_object()->set("activation_languages", json::Array{});
    CHECK(parse_manifest(json::write(source)));
    source.as_object()->erase("entry"); source.as_object()->erase("commands"); source.as_object()->erase("events");
    CHECK_FALSE(parse_manifest(json::write(source)));
}
TEST_CASE("plugin settings: per-key layering follows native language precedence") {
    config::Settings settings(config::builtin_schema());
    REQUIRE(settings.set_layer_text(config::Layer::kUser, R"({"plugin_settings":{"demo":{"size":5,"label":"user"}},
        "[cpp]":{"plugin_settings":{"demo":{"size":6}}}})", "user"));
    REQUIRE(settings.set_layer_text(config::Layer::kProject, R"({"plugin_settings":{"demo":{"size":7,"mode":"two"}}})", "project"));
    REQUIRE(settings.set_layer_text(config::Layer::kCommandLine, R"({"plugin_settings":{"demo":{"size":8}}})", "cli"));
    const auto captured = settings.layer_values("plugin_settings", "cpp");
    auto resolved = resolve_settings(settings_manifest(), captured);
    CHECK(resolved.values.find("size")->as_integer() == 6);
    CHECK(*resolved.values.find("label")->as_string() == "user");
    CHECK(*resolved.values.find("mode")->as_string() == "two");
    CHECK(resolved.diagnostics.empty());
    CHECK(resolve_settings(settings_manifest(), settings.layer_values("plugin_settings", "python")).values.find("size")->as_integer() == 8);
    settings.clear_layer(config::Layer::kUser);
    CHECK(resolve_settings(settings_manifest(), captured).values.find("size")->as_integer() == 6);
}
TEST_CASE("plugin settings: invalid overrides preserve earlier values and respect scopes") {
    config::SettingLayers layers;
    layers[0] = parse(R"({"demo":{"size":5,"label":"user","tool":"user"},"other":{"secret":1}})");
    layers[1] = parse(R"({"demo":{"size":100,"tool":"project","mode":"invalid","unknown":true,"items":[1]}})");
    layers[3] = parse(R"({"demo":{"label":"language","tool":"language","size":"bad"}})");
    const auto result = resolve_settings(settings_manifest(), layers);
    CHECK(result.values.find("size")->as_integer() == 5);
    CHECK(*result.values.find("label")->as_string() == "user");
    CHECK(*result.values.find("tool")->as_string() == "user");
    CHECK(*result.values.find("mode")->as_string() == "one");
    CHECK(result.diagnostics.size() == 8);
    CHECK_FALSE(result.values.find("secret"));
    layers[2] = parse(R"({"demo":{"tool":"cli","data":{"b":2}}})");
    const auto cli = resolve_settings(settings_manifest(), layers);
    CHECK(*cli.values.find("tool")->as_string() == "cli");
    CHECK_FALSE(cli.values.find("data")->find("a")); CHECK(cli.values.find("data")->find("b"));
}
TEST_CASE("plugin settings: bounded values cannot inflate handler context") {
    config::SettingLayers layers;
    layers[0] = parse(R"({"demo":{"size":5}})");
    json::Object values; values.set("label", std::string(32769, 'x'));
    json::Object owner; owner.set("demo", std::move(values)); layers[1] = std::move(owner);
    auto result = resolve_settings(settings_manifest(), layers);
    CHECK(result.diagnostics.size() == 1); CHECK(result.values.find("size")->as_integer() == 5);
    json::Array many(4097, 0); json::Object data; data.set("items", std::move(many));
    layers[1].as_object()->set("demo", std::move(data));
    CHECK(resolve_settings(settings_manifest(), layers).diagnostics.size() == 1);
    json::Value deep = 0; for (int i = 0; i < 18; ++i) deep = json::Array{deep};
    layers[1].as_object()->set("demo", deep);
    CHECK(resolve_settings(settings_manifest(), layers).diagnostics.size() == 1);
    layers[1].as_object()->set("demo", parse(R"({"size":2})"));
    layers[1].as_object()->find("demo")->as_object()->set("size", std::numeric_limits<double>::infinity());
    CHECK(resolve_settings(settings_manifest(), layers).diagnostics.size() == 1);
}
TEST_CASE("plugin settings: notifications include masked common and language layers") {
    config::Settings settings(config::builtin_schema());
    REQUIRE(settings.set_layer_text(config::Layer::kProject, R"({"plugin_settings":{"other":{}},"[cpp]":{"plugin_settings":{"other":{}}}})", "project"));
    int notifications = 0;
    auto connection = settings.on_change().connect([&](const auto& keys) {
        if (std::ranges::find(keys, "plugin_settings") != keys.end()) ++notifications;
    });
    REQUIRE(settings.set_layer_text(config::Layer::kUser, R"({"plugin_settings":{"demo":{"size":5}}})", "user"));
    CHECK(notifications == 1);
    REQUIRE(settings.set_layer_text(config::Layer::kUser, R"({"plugin_settings":{"demo":{"size":5}},"[cpp]":{"plugin_settings":{"demo":{"size":6}}}})", "user"));
    CHECK(notifications == 2);
}
TEST_CASE("plugin activation: dormant until matching open, then all subscribed events") {
    Loader loader; loader.install(settings_manifest(), kScript); sentinel(loader); loader.load();
    REQUIRE(loader.service.event("startup", context("python")));
    REQUIRE(loader.service.event("document_opened", context("python")));
    REQUIRE(loader.service.event("document_saved", context("cpp"))); loader.barrier();
    CHECK_FALSE(loader.has("startup:cpp:4")); CHECK_FALSE(loader.has("opened:0:python"));
    REQUIRE(loader.service.event("document_opened", context())); loader.barrier();
    CHECK(loader.has("startup:cpp:4")); CHECK(loader.has("opened:1:cpp"));
    REQUIRE(loader.service.event("document_saved", context("python")));
    REQUIRE(loader.service.event("startup", context())); loader.barrier();
    CHECK(loader.has("saved:1:python"));
    CHECK(std::ranges::count_if(loader.seen, [](const auto& update) { return status(update).starts_with("startup:"); }) == 1);
}
TEST_CASE("plugin activation: explicit commands override manual-only gating") {
    Loader loader; auto manifest = settings_manifest(); manifest.activation_languages = std::vector<std::string>{};
    loader.install(manifest, kScript); sentinel(loader); loader.load();
    REQUIRE(loader.service.event("startup", context())); REQUIRE(loader.service.event("document_opened", context())); loader.barrier();
    CHECK_FALSE(loader.has("startup:cpp:4"));
    REQUIRE(loader.service.command("demo", "test", context("python"), json::Object{})); loader.barrier();
    CHECK(loader.has("startup:python:4")); CHECK(loader.has("command:1:4"));
}
TEST_CASE("plugin activation: language changes activate once and reload resets hosts") {
    Loader loader; loader.install(settings_manifest(), kScript); sentinel(loader); loader.load();
    REQUIRE(loader.service.activate_language(context("python"))); loader.barrier(); CHECK_FALSE(loader.has("startup:cpp:4"));
    REQUIRE(loader.service.activate_language(context())); REQUIRE(loader.service.activate_language(context())); loader.barrier();
    CHECK(std::ranges::count_if(loader.seen, [](const auto& update) { return status(update) == "opened:1:cpp"; }) == 1);
    loader.load(); REQUIRE(loader.service.activate_language(context())); loader.barrier();
    CHECK(std::ranges::count_if(loader.seen, [](const auto& update) { return status(update) == "startup:cpp:4"; }) == 2);
}
TEST_CASE("plugin activation: dependencies bypass gates with their own settings") {
    Loader loader; auto dependency = settings_manifest(); dependency.id = "dependency"; dependency.activation_languages = std::vector<std::string>{};
    loader.install(dependency, kScript);
    auto consumer = settings_manifest(); consumer.activation_languages.reset();
    auto source = parse(consumer.source); source.as_object()->set("dependencies", json::Array{"dependency"}); consumer.source = json::write(source);
    loader.install(consumer, kScript); sentinel(loader); loader.load();
    auto captured = context(); captured.settings[0] = parse(R"({"demo":{"size":5},"dependency":{"size":7}})");
    REQUIRE(loader.service.command("demo", "test", captured, json::Object{})); loader.barrier();
    CHECK(loader.has("startup:cpp:7")); CHECK(loader.has("command:0:5"));
}
TEST_CASE("plugin settings: tasks and callbacks retain the resolved source snapshot") {
    Loader loader; auto manifest = settings_manifest(); manifest.activation_languages.reset();
    loader.install(manifest, R"(
b3ed.on('startup',function() end)
b3ed.on('document_opened',function() end)
b3ed.on('document_saved',function() end)
b3ed.register_command('test',function(ctx)
    assert(ctx.settings.secret==nil)
    b3ed.start_task({id='scan'},function(original)
        b3ed.task_yield(); return original.settings.size
    end,function(original,result)
        assert(result.ok and result.value==original.settings.size)
        b3ed.status('task:'..original.settings.size)
    end)
end)
)");
    sentinel(loader); loader.load();
    auto captured = context(); captured.settings[0] = parse(R"({"demo":{"size":9},"other":{"secret":1}})");
    REQUIRE(loader.service.command("demo", "test", captured, json::Object{}));
    captured.settings[0].as_object()->find("demo")->as_object()->set("size", 10);
    REQUIRE(loader.wait([](const auto& update) { return status(update) == "task:9"; }));
    const auto& update = loader.seen.back(); CHECK(update.context.find("settings")->find("size")->as_integer() == 9);
}
TEST_CASE("plugin settings: configuration diagnostics are deduplicated and do not stop hosts") {
    Loader loader; loader.install(settings_manifest(), kScript); sentinel(loader); loader.load();
    auto captured = context(); captured.settings[0] = parse(R"({"demo":{"size":"bad"}})");
    REQUIRE(loader.service.command("demo", "test", captured, json::Object{}));
    REQUIRE(loader.service.command("demo", "test", captured, json::Object{})); loader.barrier();
    CHECK(loader.has("command:1:4"));
    CHECK(std::ranges::count_if(loader.seen, [](const auto& update) {
        const auto* error = update.result.find("error"); return error && error->as_string() && error->as_string()->find("expected integer") != std::string::npos;
    }) == 1);
    CHECK(std::ranges::none_of(loader.seen, [](const auto& update) { return update.stopped; }));
}
TEST_CASE("plugin activation: matching open activates a changed-only plugin without extra registrations") {
    Loader loader; auto manifest = settings_manifest();
    auto source = parse(manifest.source); source.as_object()->set("events", json::Array{"document_changed"});
    manifest.source = json::write(source);
    loader.install(manifest, R"(
b3ed.log('changed-only-activated')
b3ed.register_command('test',function() end)
b3ed.on('document_changed',function(ctx) b3ed.status('changed-only:'..ctx.settings.size) end)
)");
    sentinel(loader); loader.load();
    REQUIRE(loader.service.event("document_opened", context())); loader.barrier();
    CHECK(std::ranges::any_of(loader.seen, [](const auto& update) {
        const auto effects = plan_effects(update.result, "source");
        return effects && std::ranges::find(effects->logs, "changed-only-activated") != effects->logs.end();
    }));
    REQUIRE(loader.service.event("document_changed", context()));
    REQUIRE(loader.wait([](const auto& update) { return status(update) == "changed-only:4"; }));
}
TEST_CASE("plugin settings: quick pick replies retain their owner settings") {
    Loader loader; auto manifest = settings_manifest(); manifest.activation_languages.reset();
    loader.install(manifest, R"(
b3ed.on('startup',function() end)
b3ed.on('document_opened',function() end)
b3ed.on('document_saved',function() end)
b3ed.register_command('test',function(ctx)
    b3ed.quick_pick({items={{id='yes',label='Yes'}}},function(original,result)
        assert(original.settings.size==ctx.settings.size)
        b3ed.status('picked:'..original.settings.size)
    end)
end)
)");
    loader.load(); auto captured = context(); captured.settings[0] = parse(R"({"demo":{"size":11}})");
    REQUIRE(loader.service.command("demo", "test", captured, json::Object{}));
    REQUIRE(loader.wait([](const auto& update) { const auto plan = plan_effects(update.result, "source"); return plan && plan->quick_pick.has_value(); }));
    const auto pick = loader.seen.back(); const auto plan = plan_effects(pick.result, "source"); REQUIRE(plan); REQUIRE(plan->quick_pick);
    REQUIRE(loader.service.reply("demo", pick.generation, plan->quick_pick->token, pick.context, json::Object{}, 0));
    REQUIRE(loader.wait([](const auto& update) { return status(update) == "picked:11"; }));
}
