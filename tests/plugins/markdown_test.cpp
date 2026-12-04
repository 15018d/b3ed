// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include <fstream>
#include "plugins/completions.hpp"
#include "plugins/effects.hpp"
#include "plugins/runtime.hpp"
#include "tests/temp_dir.hpp"
#include "tests/plugin_package.hpp"
using namespace b3ed;
using namespace b3ed::plugins;
namespace {
struct Markdown {
    std::unique_ptr<Runtime> runtime;
    std::string text;
    json::Object context;
    explicit Markdown(std::string source, std::string path = "notes.md") : text(std::move(source)) {
        auto manifest = test::plugin_package("markdown"); REQUIRE(manifest);
        runtime = std::make_unique<Runtime>(std::move(*manifest));
        context.set("buffer", 1); context.set("view", 2); context.set("version", 3); context.set("text", text); context.set("path", std::move(path));
        context.set("read_only", false); context.set("completion_generation", 4);
        select(text.size(), text.size());
        const auto result = call("activate", ""); INFO(json::write(result)); REQUIRE(result.find("ok")->as_bool() == true);
    }
    void select(std::size_t start, std::size_t finish) {
        json::Object selection; selection.set("start", static_cast<std::int64_t>(start)); selection.set("finish", static_cast<std::int64_t>(finish));
        context.set("selections", json::Array{std::move(selection)});
    }
    json::Value call(std::string method, std::string name, json::Object args = {}, std::int64_t token = 0) {
        json::Object request; request.set("method", std::move(method)); request.set("name", std::move(name));
        request.set("context", context); request.set("args", std::move(args)); request.set("token", token); return runtime->call(request);
    }
    Effects plan(const json::Value& result) {
        INFO(json::write(result)); const auto effects = plan_effects(result, text); REQUIRE(effects); return *effects;
    }
    Effects invoke(std::string name, std::string method = "command", json::Object args = {}) {
        auto effects = plan(call(std::move(method), std::move(name), std::move(args)));
        if (effects.tasks.empty() || effects.tasks.front().token == 0) return effects;
        REQUIRE(effects.tasks.size() == 1); const auto token = effects.tasks.front().token;
        for (int step = 0; step < 2000; ++step) {
            const auto result = call("task_step", "", {}, token);
            if (result.find("task_pending")) continue;
            return plan(result);
        }
        FAIL("Markdown task did not finish"); return {};
    }
    DocumentViewSpec preview() {
        const auto effects = invoke("preview"); REQUIRE(effects.panels.size() == 1); REQUIRE(effects.panels.front().document_view);
        return *effects.panels.front().document_view;
    }
};
json::Value parsed(std::string_view text) { const auto value = json::parse(text); REQUIRE(value); return *value; }
}
TEST_CASE("Markdown package: explicit installation, disable and removal") {
    CHECK(discover({}, {}).plugins.empty());
    const test::TempDir dir;
    const auto root = dir.path() / "markdown";
    CHECK(discover(dir.path(), {}).plugins.empty());
    std::filesystem::copy(test::plugin_package_path("markdown"), root, std::filesystem::copy_options::recursive);
    const auto installed = discover(dir.path(), {}); REQUIRE(installed.plugins.size() == 1);
    CHECK(installed.plugins.front().id == "markdown"); CHECK(installed.diagnostics.empty());
    CHECK(discover(dir.path(), {"markdown"}).plugins.empty());
    CHECK_FALSE(read_resource(root, "../main.lua")); CHECK_FALSE(read_resource(root, "other.lua"));
    CHECK(read_resource(root, "markdown.lua"));
    std::filesystem::remove_all(root);
    CHECK(discover(dir.path(), {}).plugins.empty());
}
TEST_CASE("Markdown package: missing entry and modules fail without embedded resources") {
    const test::TempDir dir;
    auto manifest = test::plugin_package("markdown"); REQUIRE(manifest);
    manifest->root = dir.path();
    Runtime missing_entry(*manifest);
    json::Object activate; activate.set("method", "activate");
    CHECK(missing_entry.call(activate).find("ok")->as_bool() == false);
    std::filesystem::copy_file(test::plugin_package_path("markdown") / "main.lua", dir.path() / "main.lua");
    Runtime missing_module(std::move(*manifest));
    CHECK(missing_module.call(activate).find("ok")->as_bool() == false);
}
TEST_CASE("document views: strict structured data, UTF-8 source boundaries and atomic ownership") {
    const auto value = parsed(R"({"id":"preview","title":"Preview","blocks":[{"kind":"heading","level":2,"spans":[{"text":"Привет","style":"strong"}],"source":{"start":0,"finish":2}}],"navigation":[{"label":"Tag","group":"Tags","source":{"start":2,"finish":2}}]})");
    const auto op = parse_panel(value, false, false, true); REQUIRE(op); REQUIRE(op->document_view);
    CHECK(validate_document_view(*op->document_view, "é")); CHECK_FALSE(validate_document_view(*op->document_view, ""));
    auto split = *op->document_view; split.blocks.front().source->finish = 1; CHECK_FALSE(validate_document_view(split, "é"));
    auto invalid = value; invalid.as_object()->set("append", true); CHECK_FALSE(parse_panel(invalid, false, false, true));
    invalid = value; invalid.as_object()->find("blocks")->as_array()->front().as_object()->set("kind", "html"); CHECK_FALSE(parse_document_view(invalid));
    invalid = value; invalid.as_object()->find("blocks")->as_array()->front().as_object()->set("on_click", "work"); CHECK_FALSE(parse_document_view(invalid));
    invalid = value; invalid.as_object()->find("blocks")->as_array()->front().as_object()->set("spans", json::Array{parsed(R"({"text":"x","style":"script"})")}); CHECK_FALSE(parse_document_view(invalid));
    PanelStore store; REQUIRE(store.apply("a", std::span(&*op, 1))); REQUIRE(store.apply("b", std::span(&*op, 1)));
    auto too_big = *op; too_big.document_view->blocks.front().spans.front().text.assign(256U * 1024U, 'x');
    std::vector<PanelOperation> batch{*op, too_big}; CHECK_FALSE(store.apply("a", batch)); CHECK(store.find({"a", "preview"})->revision == 1);
    store.remove_owner("a"); CHECK_FALSE(store.find({"a", "preview"})); CHECK(store.find({"b", "preview"}));
}
TEST_CASE("completion API: ranges, bounded UTF-8 items and exclusive effects") {
    const auto value = parsed(R"json({"start":0,"finish":2,"items":[{"label":"Link","detail":"Snippet","text":"[${1:label}](${2:path})","snippet":true}]})json");
    const auto spec = parse_completions(value, "é"); REQUIRE(spec); CHECK(spec->items.front().snippet);
    auto bad = value; bad.as_object()->set("start", 1); CHECK_FALSE(parse_completions(bad, "é"));
    bad = value; bad.as_object()->set("finish", 3); CHECK_FALSE(parse_completions(bad, "é"));
    bad = value; bad.as_object()->set("items", json::Array(129, parsed(R"({"label":"x","text":"x"})"))); CHECK_FALSE(parse_completions(bad, "é"));
    bad = value; bad.as_object()->find("items")->as_array()->front().as_object()->set("label", "a\nb"); CHECK_FALSE(parse_completions(bad, "é"));
    json::Object effect; effect.set("type", "completions"); effect.set("options", value);
    json::Object result; result.set("ok", true); result.set("effects", json::Array{effect}); CHECK(plan_effects(result, "é"));
    result.find("effects")->as_array()->push_back(parsed(R"({"type":"command","name":"app.quit","args":{}})")); CHECK_FALSE(plan_effects(result, "é"));
}
TEST_CASE("Markdown package: native preview, Unicode tags, code isolation and source navigation") {
    const std::string text = "# Привет\n\nText **bold** and *emphasis* with `code`, [link](local.md) and #заметки.\n\n"
        "- [x] Done\n- [ ] Next #todo\n\n> Quote\n\n```cpp\n#hidden\nint x;\n```\n\n---\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n";
    Markdown vm(text); const auto view = vm.preview(); REQUIRE(view.navigation.size() == 3);
    CHECK(view.navigation.front().label == "Привет"); CHECK(view.navigation[1].label == "#todo"); CHECK(view.navigation[2].label == "#заметки");
    CHECK(validate_document_view(view, text));
    bool code = false, strong = false, link = false, task = false, table = false;
    for (const auto& block : view.blocks) {
        code = code || block.kind == BlockKind::Code; table = table || block.kind == BlockKind::TableRow;
        for (const auto& span : block.spans) { strong = strong || span.style == SpanStyle::Strong; link = link || span.style == SpanStyle::Link; task = task || span.text.find("☑") != std::string::npos; }
    }
    CHECK(code); CHECK(strong); CHECK(link); CHECK(task); CHECK(table);
    const auto changed = vm.invoke("document_changed", "event"); REQUIRE(changed.panels.size() == 1); CHECK_FALSE(changed.panels.front().show);
    const auto closed = vm.invoke("document_closed", "event"); REQUIRE(closed.panels.size() == 1); CHECK(closed.panels.front().close);
    CHECK(vm.invoke("document_changed", "event").panels.empty());
}
TEST_CASE("Markdown package: empty documents, setext headings, inline-code tags and shortened previews") {
    Markdown empty(""); CHECK(empty.preview().blocks.empty());
    Markdown setext("Title\n=====\n\nSecond\n------\n\n`#hidden` #shown\n"); const auto view = setext.preview();
    REQUIRE(view.navigation.size() == 3); CHECK(view.navigation[0].label == "Title"); CHECK(view.navigation[1].label == "Second"); CHECK(view.navigation[2].label == "#shown");
    std::string large; for (int i = 0; i < 1000; ++i) large += "# Heading\n\n**Text** with #tag and `code`.\n\n";
    Markdown bounded(large); const auto shortened = bounded.preview(); CHECK(shortened.blocks.size() <= 129);
    REQUIRE_FALSE(shortened.blocks.empty()); CHECK(shortened.blocks.back().spans.front().text.find("shortened") != std::string::npos);
}
TEST_CASE("Markdown package: large blocks stay within panel budgets and heading tabs are printable") {
    Markdown tabs("# First\tsection\n\nNext\tsection\n===\n");
    const auto headings = tabs.preview(); REQUIRE(headings.navigation.size() == 2);
    CHECK(headings.navigation[0].label == "First section"); CHECK(headings.navigation[1].label == "Next section");
    std::string large;
    for (int i = 0; i < 60; ++i) large += std::string(16000, 'x') + "\n\n";
    Markdown bounded(std::move(large)); const auto view = bounded.preview();
    CHECK(document_view_bytes(view) < 128U * 1024U);
    REQUIRE_FALSE(view.blocks.empty()); CHECK(view.blocks.back().spans.front().text.find("shortened") != std::string::npos);
}
TEST_CASE("plugin activation: extensions are case insensitive and combine with languages") {
    const auto manifest = test::plugin_package("markdown"); REQUIRE(manifest);
    CHECK(matches_activation(*manifest, "plain", "/notes/README.MD"));
    CHECK(matches_activation(*manifest, "markdown", "/notes/untitled"));
    CHECK_FALSE(matches_activation(*manifest, "cpp", "/notes.md/source.cpp"));
    CHECK_FALSE(matches_activation(*manifest, "plain", "/notes/untitled"));
    CHECK_FALSE(parse_manifest(R"({"api_version":1,"id":"bad","name":"Bad","entry":"main.lua","activation_extensions":[".md"]})"));
}
TEST_CASE("Markdown package: formatting preserves Unicode selections and templates use snippet insertion") {
    Markdown vm("Привет"); vm.select(0, vm.text.size()); const auto bold = vm.invoke("bold"); REQUIRE(bold.edits.size() == 1); CHECK(bold.edits.front().text == "**Привет**");
    vm.select(0, 0); const auto empty = vm.invoke("bold"); REQUIRE(empty.commands.size() == 1); CHECK(empty.commands.front().name == "editor.insert_snippet");
    CHECK(*empty.commands.front().args.find("text")->as_string() == "**${1:text}**$0");
    const auto link = vm.invoke("link"); REQUIRE(link.commands.size() == 1); CHECK(link.commands.front().name == "editor.insert_snippet");
    Markdown other("source", "source.cpp"); CHECK(other.invoke("preview").panels.empty());
}
TEST_CASE("Markdown package: caret completions offer local tags and slash snippets") {
    Markdown tags("#todo\n#topic\n\n#to"); json::Object args; args.set("explicit", false);
    const auto tag_result = tags.invoke("completion_requested", "event", args); REQUIRE(tag_result.completions); CHECK(tag_result.completions->range.start == tags.text.size() - 2);
    bool todo = false; for (const auto& item : tag_result.completions->items) todo = todo || item.label == "todo"; CHECK(todo);
    Markdown slash("/he"); const auto result = slash.invoke("completion_requested", "event", args); REQUIRE(result.completions); CHECK(result.completions->range.start == 0);
    CHECK(result.completions->items.front().label == "/Heading"); CHECK(result.completions->items.front().snippet);
    Markdown normal("text"); CHECK_FALSE(normal.invoke("completion_requested", "event", args).completions);
    args.set("explicit", true); CHECK(normal.invoke("completion_requested", "event", args).completions);
}
TEST_CASE("Markdown package: quick pick navigates with source ranges and cancellation has no effects") {
    Markdown vm("# First\n\n#tag\n"); const auto outline = vm.invoke("outline"); REQUIRE(outline.quick_pick); CHECK(outline.quick_pick->options.items.size() == 2);
    json::Object answer; answer.set("cancelled", false); answer.set("id", "entry.2");
    const auto selected = vm.plan(vm.call("ui_reply", "", answer, outline.quick_pick->token)); REQUIRE(selected.commands.size() == 1);
    CHECK(selected.commands.front().name == "editor.select_range"); CHECK(selected.commands.front().args.find("start")->as_integer() == 9);
    const auto again = vm.invoke("outline"); REQUIRE(again.quick_pick); answer.set("cancelled", true);
    CHECK(vm.plan(vm.call("ui_reply", "", answer, again.quick_pick->token)).commands.empty());
}

TEST_CASE("Markdown package: delimiters, escaped pipes, nested emphasis and indented code") {
    Markdown vm("foo_bar_baz and **outer *inner*** and \\*literal\\* with `` a ` b ``.\n\n"
                "plain | pipe\n\n| Name | Value |\n| --- | --- |\n| a\\|b | **strong** |\n\n    #hidden\n    code\n    - #also_hidden\n\n#visible\n");
    const auto view = vm.preview();
    std::string rendered; std::size_t tables = 0; bool nested = false;
    for (const auto& block : view.blocks) {
        for (const auto& span : block.spans) { rendered += span.text; nested = nested || span.text.find("inner") != std::string::npos; }
        if (block.kind == BlockKind::TableRow) {
            ++tables; REQUIRE(block.cells.size() == 2);
            if (tables == 2) { CHECK(block.cells[0].front().text == "a|b"); CHECK(block.cells[1].front().style == SpanStyle::Strong); }
        }
    }
    CHECK(tables == 2); CHECK(nested); CHECK(rendered.find("foo_bar_baz") != std::string::npos);
    CHECK(rendered.find("outer inner") != std::string::npos); CHECK(rendered.find("*literal*") != std::string::npos);
    CHECK(rendered.find("a ` b") != std::string::npos); CHECK(rendered.find("plain | pipe") != std::string::npos);
    REQUIRE(view.navigation.size() == 1); CHECK(view.navigation.front().label == "#visible");
}
TEST_CASE("Markdown package: tags retain original UTF-8 ranges in headings, lists and links") {
    const std::string source = "# **Заголовок** #heading\n\n- item #задача\n\n``#hidden`` [label](#target) \\#escaped #shown\n";
    Markdown vm(source); const auto view = vm.preview();
    REQUIRE(view.navigation.size() == 4);
    for (const auto& item : view.navigation) if (item.group == "Tags") CHECK(source.substr(item.source.start, item.source.finish - item.source.start) == item.label);
    CHECK(view.navigation.front().label == "Заголовок #heading");
}
TEST_CASE("document views: table cell spans are bounded, typed and counted in panel quotas") {
    auto value = parsed(R"({"id":"table","title":"Table","blocks":[{"kind":"table_row","spans":[],"cells":[[{"text":"Header","style":"strong"}],[{"text":"Value"}]]}]})");
    const auto operation = parse_panel(value, false, false, true); REQUIRE(operation); REQUIRE(operation->document_view);
    CHECK(document_view_bytes(*operation->document_view) == 11);
    auto* block = value.as_object()->find("blocks")->as_array()->front().as_object();
    block->set("kind", "paragraph"); CHECK_FALSE(parse_panel(value, false, false, true));
    block->set("kind", "table_row"); block->set("cells", json::Array(13, json::Array{})); CHECK_FALSE(parse_panel(value, false, false, true));
}
TEST_CASE("Markdown package: cache shares complete versions and invalidates changed paths") {
    test::TempDir directory;
    const auto package = test::plugin_package("markdown"); REQUIRE(package);
    const auto module = read_resource(package->root, "markdown.lua"); REQUIRE(module);
    std::ofstream(directory.path() / "markdown.lua") << *module;
    std::ofstream(directory.path() / "main.lua") << R"lua(
local api = require("b3ed")
local markdown = require("markdown")
local parse, count = markdown.parse, 0
markdown.parse = function(text) count = count + 1; return parse(text) end
api.register_command("probe", function(ctx)
    api.start_task({id="parse"}, function(original) return markdown.cached(original) end,
        function() api.status("parses:" .. count) end)
end)
)lua";
    auto manifest = parse_manifest(R"({"api_version":1,"id":"cache","name":"Cache","entry":"main.lua","commands":[{"name":"probe","title":"Probe"}]})");
    REQUIRE(manifest); manifest->root = directory.path();
    Markdown vm("# Title\n#tag\n"); vm.runtime = std::make_unique<Runtime>(std::move(*manifest));
    REQUIRE(vm.call("activate", "").find("ok")->as_bool() == true);
    CHECK(vm.invoke("probe").status == "parses:1"); CHECK(vm.invoke("probe").status == "parses:1");
    vm.context.set("version", 4); CHECK(vm.invoke("probe").status == "parses:2");
    vm.context.set("path", "other.md"); CHECK(vm.invoke("probe").status == "parses:3");
}
