// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include "plugins/panels.hpp"
#include "plugins/effects.hpp"
#include "plugins/runtime.hpp"
#include "tests/temp_dir.hpp"
#include <fstream>
using namespace b3ed;
using namespace b3ed::plugins;
namespace {
PanelOperation operation(std::string id = "report", std::string text = "text") {
    PanelOperation op; op.id = std::move(id); op.title = "Report"; op.text = std::move(text); return op;
}
Status apply(PanelStore& store, std::string_view owner, PanelOperation op) { return store.apply(owner, std::span(&op, 1)); }
json::Value call(std::string method, json::Value args = json::Object{}) {
    json::Object request; request.set("method", std::move(method)); request.set("name", "test"); request.set("context", json::Object{}); request.set("args", std::move(args)); return request;
}
}
TEST_CASE("plugin panels: strict text descriptors, controls and flags") {
    auto good = json::parse(R"({"id":"report","title":"Отчёт","text":"one\n\tдва","append":true,"show":false})"); REQUIRE(good);
    auto parsed = parse_panel(*good); REQUIRE(parsed); CHECK(parsed->append); CHECK_FALSE(parsed->show);
    for (const auto input : {"[]", "{}", R"({"id":"../report","title":"Report"})", R"({"id":"report","title":"Report\n"})",
        R"({"id":"report","title":"Report","text":"\u001b[31m"})", R"({"id":"report","title":"Report","append":1})",
        R"({"id":"report","title":"Report","show":false,"focus":true})", R"({"id":"report","title":"Report","extra":true})"}) {
        const auto value = json::parse(input); REQUIRE(value); CHECK_FALSE(parse_panel(*value));
    }
    json::Object close; close.set("id", "report"); CHECK(parse_panel(close, true)); close.set("text", "x"); CHECK_FALSE(parse_panel(close, true));
    json::Object long_text; long_text.set("id", "report"); long_text.set("title", "Report"); long_text.set("text", std::string(65537, 'x')); CHECK_FALSE(parse_panel(long_text));
}
TEST_CASE("plugin panels: replacement, append and ownership are independent") {
    PanelStore store; REQUIRE(apply(store, "one", operation())); REQUIRE(apply(store, "two", operation("report", "other")));
    auto append = operation("report", "\nnext"); append.append = true;
    REQUIRE(apply(store, "one", append)); REQUIRE(store.find({"one", "report"})); CHECK(store.find({"one", "report"})->text == "text\nnext");
    CHECK(store.find({"two", "report"})->text == "other");
    auto close = operation(); close.close = true; REQUIRE(apply(store, "one", close)); CHECK_FALSE(store.find({"one", "report"}));
    REQUIRE(apply(store, "one", close)); CHECK(store.find({"two", "report"}));
    store.remove_owner("two"); CHECK(store.all().empty());
}
TEST_CASE("plugin panels: quota failures roll back the whole batch") {
    PanelStore store; REQUIRE(apply(store, "one", operation()));
    std::vector<PanelOperation> ops;
    for (int i = 0; i < 9; ++i) ops.push_back(operation("p" + std::to_string(i)));
    CHECK_FALSE(store.apply("one", ops)); CHECK(store.all().size() == 1);
    auto append = operation("report", std::string(65536, 'a')); append.append = true;
    REQUIRE(apply(store, "two", operation("report", "")));
    for (int i = 0; i < 4; ++i) REQUIRE(apply(store, "two", append));
    CHECK_FALSE(apply(store, "two", append)); CHECK(store.find({"two", "report"})->text.size() == 262144);
    const std::vector<PanelOperation> invalid{operation("report", "changed"), operation("too_big", std::string(262145, 'b'))};
    CHECK_FALSE(store.apply("one", invalid)); CHECK(store.find({"one", "report"})->text == "text");
}
TEST_CASE("plugin panels: global count and bytes stay bounded and reset releases owners") {
    PanelStore store;
    for (int i = 0; i < 64; ++i) REQUIRE(apply(store, "owner" + std::to_string(i), operation()));
    CHECK_FALSE(apply(store, "extra", operation())); CHECK(store.all().size() == 64);
    store.clear(); CHECK(store.all().empty());
    for (int i = 0; i < 8; ++i) REQUIRE(apply(store, "owner" + std::to_string(i), operation("report", std::string(262144, 'x'))));
    CHECK_FALSE(apply(store, "extra", operation())); CHECK(store.all().size() == 8);
    store.remove_owner("owner0"); REQUIRE(apply(store, "extra", operation()));
}
TEST_CASE("plugin panels: VM stages and rolls back panel effects and rejects mixed actions") {
    const test::TempDir dir;
    std::ofstream(dir.path() / "main.lua") << R"(
        b3ed.register_command('test',function(ctx,args)
            b3ed.show_panel({id='report',title='Report',text='text'})
            if args.fail then error('rollback') end
            if args.edit then b3ed.edit({{start=0,finish=0,text='x'}}) end
            if args.command then b3ed.run_command('app.new_file') end
            if args.pick then b3ed.quick_pick({items={{id='a',label='A'}}},function() end) end
            b3ed.close_panel('old')
        end)
    )";
    const auto value = json::parse(R"({"api_version":1,"id":"panels","name":"Panels","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})"); REQUIRE(value);
    auto manifest = parse_manifest(json::write(*value)); REQUIRE(manifest); manifest->root = dir.path(); Runtime runtime(std::move(*manifest));
    REQUIRE(runtime.call(call("activate")).find("ok")->as_bool() == true);
    auto plan = plan_effects(runtime.call(call("command")), ""); REQUIRE(plan); REQUIRE(plan->panels.size() == 2); CHECK(plan->panels[1].close);
    for (const auto key : {"fail", "edit", "command", "pick"}) {
        json::Object args; args.set(key, true); const auto failed = runtime.call(call("command", args)); CHECK(failed.find("ok")->as_bool() == false); CHECK_FALSE(failed.find("effects"));
    }
    CHECK(plan_effects(runtime.call(call("command")), ""));
}
TEST_CASE("plugin panels: parent validates host effects and refuses mixed requests") {
    for (const auto input : {
        R"({"ok":true,"effects":[{"type":"panel","options":{"id":"a","title":"A","unknown":true}}]})",
        R"({"ok":true,"effects":[{"type":"panel","options":{"id":"a","title":"A"}},{"type":"command","name":"app.new_file","args":{}}]})",
        R"({"ok":true,"effects":[{"type":"close_panel","options":{"id":"a","text":"x"}}]})"}) {
        const auto value = json::parse(input); REQUIRE(value); CHECK_FALSE(plan_effects(*value, ""));
    }
}
