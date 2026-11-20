// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Формы используют объявленные команды и отдельное владение заданиями, без Lua-замыканий UI.
#include <doctest/doctest.h>
#include <atomic>
#include <fstream>
#include <thread>
#include "plugins/panels.hpp"
#include "plugins/effects.hpp"
#include "plugins/runtime.hpp"
#include "plugins/service.hpp"
#include "tests/temp_dir.hpp"
using namespace b3ed;
using namespace b3ed::plugins;
using namespace std::chrono_literals;
namespace {
constexpr auto kForm = R"({"id":"note","title":"Note","fields":[{"id":"path","label":"Path","text":"/tmp/é.txt"}],"actions":[{"id":"save","label":"Save","command":"work"}],"focus":true})";
constexpr auto kManifest = R"({"api_version":1,"id":"forms","name":"Forms","entry":"main.lua","commands":[{"name":"open","title":"Open"},{"name":"work","title":"Work"}]})";
constexpr auto kScript = R"(
local n=0
b3ed.register_command('open',function(ctx,args)
    if args.probe then b3ed.status('alive:'..n);return end
    if args.pick then b3ed.quick_pick({items={{id='a',label='A'}}},function() b3ed.status('picked') end);return end
    b3ed.show_form({id='note',title='Note',fields={{id='path',label='Path',text=''}},
        actions={{id='save',label='Save',command=args.command or 'work'}},focus=true})
    if args.fail then error('rollback') end
    if args.task then b3ed.start_task({id='invalid'},function() end,function() end) end
end)
b3ed.register_command('work',function(ctx,args)
    b3ed.start_task({id='form'},function()
        n=n+1
        if args.wait then b3ed.task_sleep(30000) end
        return ctx.text
    end,function(_,answer) assert(answer.ok);b3ed.status('complete') end)
end)
)";
Context context() {
    json::Object value; value.set("buffer", 1); value.set("view", 2); value.set("version", 0); value.set("text", "source"); value.set("path", "a.txt");
    Context result; result.metadata = std::move(value); return result;
}
std::string status(const Update& update) { const auto plan = plan_effects(update.result, "source"); return plan ? plan->status : ""; }
bool wait_until(const std::function<bool()>& ready) {
    const auto deadline = std::chrono::steady_clock::now() + 8s;
    while (std::chrono::steady_clock::now() < deadline) { if (ready()) return true; std::this_thread::sleep_for(5ms); }
    return false;
}
struct Loader {
    test::TempDir dir;
    std::atomic<int> wakes{0};
    Service service{[this] { ++wakes; }};
    Loader() {
        const auto root = dir.path() / "forms"; std::filesystem::create_directory(root);
        std::ofstream(root / "plugin.json") << kManifest; std::ofstream(root / "main.lua") << kScript;
        service.reload(dir.path(), {}); REQUIRE(wait_until([&] { return !service.take().empty(); }));
    }
    std::vector<Update> wait(const std::function<bool(const Update&)>& predicate) {
        std::vector<Update> seen;
        REQUIRE(wait_until([&] {
            auto updates = service.take(); bool found = false;
            for (auto& update : updates) { found = predicate(update) || found; seen.push_back(std::move(update)); } return found;
        }));
        return seen;
    }
    void probe(std::string_view expected) {
        json::Object args; args.set("probe", true); REQUIRE(service.command("forms", "open", context(), args));
        const auto seen = wait([&](const auto& update) { return status(update) == expected; });
        for (const auto& update : seen) CHECK_FALSE(update.stopped);
    }
};
}
TEST_CASE("plugin forms: schema validates labels, unique ids, values, flags and quotas") {
    const auto form = json::parse(kForm); REQUIRE(form); const auto parsed = parse_panel(*form, false, true); REQUIRE(parsed); REQUIRE(parsed->form);
    CHECK(parsed->form->fields.front().text == "/tmp/é.txt"); CHECK(parsed->form->actions.front().command == "work");
    for (const auto* bad : {R"({})", R"({"id":"a","title":"A","fields":[],"actions":[]})",
        R"({"id":"a","title":"A","fields":[{"id":"p","label":"P","text":"a\nb"}],"actions":[{"id":"go","label":"Go","command":"work"}]})"}) {
        const auto value = json::parse(bad); REQUIRE(value); CHECK_FALSE(parse_panel(*value, false, true));
    }
    auto duplicate = *form; auto* fields = duplicate.as_object()->find("fields")->as_array(); fields->push_back(fields->front());
    CHECK_FALSE(parse_panel(duplicate, false, true));
    auto unknown = *form; unknown.as_object()->set("text", "not a text panel"); CHECK_FALSE(parse_panel(unknown, false, true));
    unknown = *form; unknown.as_object()->find("fields")->as_array()->front().as_object()->set("text", std::string(8193, 'x')); CHECK_FALSE(parse_panel(unknown, false, true));
}
TEST_CASE("plugin forms: input values become command arguments with exact UTF-8 byte limits") {
    const auto value = json::parse(kForm); REQUIRE(value); const auto form = parse_panel(*value, false, true); REQUIRE(form); REQUIRE(form->form);
    const auto args = form_arguments(*form->form, {"/tmp/Привет🙂"}); REQUIRE(args); CHECK(*args->find("path")->as_string() == "/tmp/Привет🙂");
    CHECK_FALSE(form_arguments(*form->form, {})); CHECK_FALSE(form_arguments(*form->form, {"two\nlines"}));
    CHECK_FALSE(form_arguments(*form->form, {std::string(8193, 'x')})); CHECK(form_arguments(*form->form, {std::string(8192, 'x')}));
}
TEST_CASE("plugin forms: text and forms share ownership, replacement revisions and transactional limits") {
    PanelStore store; const auto value = json::parse(kForm); REQUIRE(value); auto form = parse_panel(*value, false, true); REQUIRE(form);
    REQUIRE(store.apply("one", std::span(&*form, 1))); const auto* saved = store.find({"one", "note"}); REQUIRE(saved); REQUIRE(saved->form); const auto revision = saved->revision;
    REQUIRE(store.apply("one", std::span(&*form, 1))); CHECK(store.find({"one", "note"})->revision > revision);
    REQUIRE(store.apply("two", std::span(&*form, 1)));
    PanelOperation text; text.id = "note"; text.title = "Text"; text.text = "output"; REQUIRE(store.apply("one", std::span(&text, 1)));
    CHECK_FALSE(store.find({"one", "note"})->form); CHECK(store.find({"two", "note"})->form);
    std::vector<PanelOperation> batch(9, *form); for (std::size_t i = 0; i < batch.size(); ++i) batch[i].id = "f" + std::to_string(i);
    CHECK_FALSE(store.apply("one", batch)); CHECK(store.find({"one", "note"})->text == "output");
}
TEST_CASE("plugin forms: Lua stages forms, checks local commands and rolls back failed handlers") {
    test::TempDir dir; std::ofstream(dir.path() / "main.lua") << kScript;
    auto manifest = parse_manifest(kManifest); REQUIRE(manifest); manifest->root = dir.path(); Runtime runtime(std::move(*manifest));
    const auto call = [&](std::string method, json::Value args = json::Object{}) {
        json::Object request; request.set("method", std::move(method)); request.set("name", "open"); request.set("context", context().metadata);
        request.set("args", std::move(args)); return runtime.call(request);
    };
    REQUIRE(call("activate").find("ok")->as_bool() == true);
    const auto plan = plan_effects(call("command"), "source"); REQUIRE(plan); REQUIRE(plan->panels.size() == 1); CHECK(plan->panels.front().form);
    for (const auto* flag : {"fail", "task"}) { json::Object args; args.set(flag, true); CHECK(call("command", args).find("ok")->as_bool() == false); }
    json::Object args; args.set("command", "app.quit"); CHECK(call("command", args).find("ok")->as_bool() == false);
    CHECK(call("command").find("ok")->as_bool() == true);
}
TEST_CASE("plugin forms: closing a resource cancels suspended work and preserves its Lua host") {
    Loader loader; auto source = context(); const auto resource = std::make_shared<CancellationState>(); source.resource = resource;
    json::Object args; args.set("wait", true); REQUIRE(loader.service.command("forms", "work", source, args));
    REQUIRE(wait_until([&] {
        json::Object probe; probe.set("probe", true); REQUIRE(loader.service.command("forms", "open", context(), probe));
        const auto seen = loader.wait([](const auto& update) { return status(update).starts_with("alive:"); });
        return std::ranges::any_of(seen, [](const auto& update) { return status(update) == "alive:1"; });
    }));
    loader.service.invalidate_resource(resource); loader.probe("alive:1");
    REQUIRE(loader.service.command("forms", "work", context(), json::Object{})); loader.wait([](const auto& update) { return status(update) == "complete"; });
}
TEST_CASE("plugin forms: cancelled queued commands and completed UI results cannot escape their resource") {
    Loader loader; auto source = context(); const auto resource = std::make_shared<CancellationState>(); source.resource = resource;
    loader.service.invalidate_resource(resource); REQUIRE(loader.service.command("forms", "work", source, json::Object{})); loader.probe("alive:0");
    source.resource = std::make_shared<CancellationState>(); const auto next = source.resource;
    const auto before = loader.wakes.load(); REQUIRE(loader.service.command("forms", "work", source, json::Object{}));
    REQUIRE(wait_until([&] { return loader.wakes.load() >= before + 2; }));
    loader.service.invalidate_resource(next);
    for (const auto& update : loader.service.take()) CHECK(status(update) != "complete");
    loader.probe("alive:1");
}
TEST_CASE("plugin forms: replacing an owned task from another command cancels its action resource") {
    Loader loader; auto source = context(); const auto resource = std::make_shared<CancellationState>(); source.resource = resource;
    json::Object args; args.set("wait", true); REQUIRE(loader.service.command("forms", "work", source, args));
    REQUIRE(wait_until([&] {
        json::Object probe; probe.set("probe", true); REQUIRE(loader.service.command("forms", "open", context(), probe));
        const auto seen = loader.wait([](const auto& update) { return status(update).starts_with("alive:"); });
        return std::ranges::any_of(seen, [](const auto& update) { return status(update) == "alive:1"; });
    }));
    REQUIRE(loader.service.command("forms", "work", context(), json::Object{}));
    loader.wait([](const auto& update) { return status(update) == "complete"; });
    CHECK(resource->cancelled.load()); loader.probe("alive:2");
}
TEST_CASE("plugin forms: nested picker replies release callbacks after the owning form closes") {
    Loader loader; auto source = context(); const auto resource = std::make_shared<CancellationState>(); source.resource = resource;
    json::Object args; args.set("pick", true); REQUIRE(loader.service.command("forms", "open", source, args));
    const auto seen = loader.wait([](const auto& update) { const auto plan = plan_effects(update.result, "source"); return plan && plan->quick_pick.has_value(); });
    for (const auto& update : seen) {
        const auto plan = plan_effects(update.result, "source"); if (!plan || !plan->quick_pick) continue;
        loader.service.invalidate_resource(resource);
        REQUIRE(loader.service.reply("forms", update.generation, plan->quick_pick->token, update.context, json::Object{}, 0, true, {}, update.document, resource));
    }
    loader.probe("alive:0"); REQUIRE(loader.service.command("forms", "open", context(), args));
    loader.wait([](const auto& update) { const auto plan = plan_effects(update.result, "source"); return plan && plan->quick_pick.has_value(); });
}
