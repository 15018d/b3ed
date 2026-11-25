// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "ui/contexts.hpp"

using namespace b3ed;
using namespace b3ed::ui;
using Op = ContextCondition::Op;

namespace {

platform::KeyEvent key(std::string_view chord) {
    const auto c = parse_chord(chord);
    REQUIRE(c);
    return {c->key, c->ch, c->mods, true, false};
}

struct Editor {
    std::shared_ptr<Document> doc;
    CellMeasurer measurer{10, 20};
    MemoryClipboard clipboard;
    std::unique_ptr<EditorController> ed;
    explicit Editor(std::string_view text) {
        doc = std::make_shared<Document>(text, LineEnding::LF);
        ed = std::make_unique<EditorController>(doc, measurer, clipboard);
    }
};

std::string load(Keymap& k, std::string_view json, const ContextProvider* ctx) {
    std::vector<std::string> diags;
    REQUIRE(k.load_json(json, "kb.json", nullptr, diags, ctx));
    std::string all;
    for (const auto& d : diags) all += d + "\n";
    return all;
}

}  // namespace

TEST_CASE("contexts: test_condition operators") {
    const auto cond = [](Op op, json::Value operand) { return ContextCondition{"k", op, std::move(operand), false}; };
    CHECK(test_condition(ContextCondition{"k"}, json::Value(true)));  // по умолчанию: equal true
    CHECK_FALSE(test_condition(ContextCondition{"k"}, json::Value(false)));
    CHECK(test_condition(cond(Op::kEqual, 2), json::Value(2.0)));  // 2 == 2.0
    CHECK(test_condition(cond(Op::kNotEqual, "a"), json::Value("b")));
    CHECK(test_condition(cond(Op::kRegexMatch, "^\\s*$"), json::Value("   ")));
    CHECK_FALSE(test_condition(cond(Op::kRegexMatch, "ab"), json::Value("xaby")));  // вся строка
    CHECK(test_condition(cond(Op::kRegexContains, "ab"), json::Value("xaby")));       // вхождение
    CHECK(test_condition(cond(Op::kNotRegexContains, "zz"), json::Value("xaby")));
    CHECK_FALSE(test_condition(cond(Op::kRegexMatch, "a"), json::Value(1)));  // regex по не-строке — нет
}

TEST_CASE("contexts: editor keys and match_all") {
    Editor e("    foo bar\nbaz");
    const EditorContext ctx(*e.ed);
    e.ed->set_selections(SelectionSet({Selection::caret(2), Selection::range(8, 11)}));

    CHECK(*ctx.evaluate({"selection_empty", Op::kEqual, true, false}));       // хотя бы одно пустое
    CHECK_FALSE(*ctx.evaluate({"selection_empty", Op::kEqual, true, true}));  // не все
    CHECK(*ctx.evaluate({"has_multiple_selections"}));
    CHECK(*ctx.evaluate({"num_selections", Op::kEqual, 2, false}));
    CHECK(*ctx.evaluate({"preceding_text", Op::kRegexMatch, "^\\s*$", false}));  // каретка в отступе
    CHECK_FALSE(*ctx.evaluate({"preceding_text", Op::kRegexMatch, "^\\s*$", true}));
    CHECK(*ctx.evaluate({"text", Op::kEqual, "bar", false}));
    CHECK(*ctx.evaluate({"following_text", Op::kEqual, "", false}));  // после «bar» — конец строки
    CHECK_FALSE(*ctx.evaluate({"word_wrap"}));
    CHECK_FALSE(ctx.evaluate({"no_such_key"}).has_value());
}

TEST_CASE("contexts: whitespace checkbox follows the view rather than stored settings") {
    Editor e("a b");
    const EditorContext ctx(*e.ed);
    CHECK_FALSE(*ctx.evaluate({"whitespace_visible"}));
    auto options = e.ed->options(); options.draw_white_space = WhitespaceMode::Selection;
    e.ed->set_options(options);
    CHECK(*ctx.evaluate({"whitespace_visible"}));
    e.ed->execute(EditorCommand::ToggleWhitespace);
    CHECK_FALSE(*ctx.evaluate({"whitespace_visible"}));
}

TEST_CASE("contexts: bindings with different contexts coexist, last active wins") {
    Editor e("abc");
    const EditorContext ctx(*e.ed);
    Keymap k;
    const std::string diags = load(k, R"([
        { "keys": ["tab"], "command": "plain" },
        { "keys": ["tab"], "command": "with_selection",
          "context": [{ "key": "selection_empty", "operand": false, "match_all": true }] },
        { "keys": ["ctrl+k", "ctrl+x"], "command": "chord_multi",
          "context": [{ "key": "has_multiple_selections" }] },
    ])", &ctx);
    CHECK(diags.empty());
    CHECK(k.size() == 3);

    e.ed->set_selections(SelectionSet(Selection::caret(1)));
    CHECK(k.feed(key("tab"), &ctx).binding->command == "plain");
    e.ed->set_selections(SelectionSet(Selection::range(0, 2)));
    CHECK(k.feed(key("tab"), &ctx).binding->command == "with_selection");
    CHECK(k.feed(key("tab"), nullptr).binding->command == "plain");  // без контекста — только безусловные

    // Аккорд активен только при нескольких курсорах: иначе ctrl+k — не префикс.
    CHECK(k.feed(key("ctrl+k"), &ctx).kind == Keymap::Match::Kind::kNone);
    e.ed->set_selections(SelectionSet({Selection::caret(0), Selection::caret(2)}));
    CHECK(k.feed(key("ctrl+k"), &ctx).kind == Keymap::Match::Kind::kPrefix);
    CHECK(k.feed(key("ctrl+x"), &ctx).binding->command == "chord_multi");

    // Условное отключение удаляет только вариант с тем же контекстом.
    load(k, R"([{ "keys": ["tab"], "command": "",
        "context": [{ "key": "selection_empty", "operand": false, "match_all": true }] }])", &ctx);
    e.ed->set_selections(SelectionSet(Selection::range(0, 2)));
    CHECK(k.feed(key("tab"), &ctx).binding->command == "plain");
    load(k, R"([{ "keys": ["tab"], "command": "with_selection",
        "context": [{ "key": "selection_empty", "operand": false, "match_all": true }] }])", &ctx);
    // Безусловное отключение снимает все варианты, включая стандартные контекстные привязки.
    load(k, R"([{ "keys": ["tab"], "command": "" }])", &ctx);
    CHECK(k.feed(key("tab"), &ctx).kind == Keymap::Match::Kind::kNone);
    e.ed->set_selections(SelectionSet(Selection::caret(1)));
    CHECK(k.feed(key("tab"), &ctx).kind == Keymap::Match::Kind::kNone);
}

TEST_CASE("contexts: diagnostics") {
    Editor e("x");
    const EditorContext ctx(*e.ed);
    Keymap k;
    const std::string diags = load(k, R"([
        { "keys": ["f1"], "command": "a", "context": [{ "key": "selection_emty" }] },
        { "keys": ["f2"], "command": "a", "context": [{ "key": "text", "operator": "like" }] },
        { "keys": ["f3"], "command": "a", "context": [{ "key": "text", "operator": "regex_match", "operand": "(" }] },
        { "keys": ["f4"], "command": "a", "context": [{ "key": "text", "operator": "regex_contains", "operand": 5 }] },
        { "keys": ["f5"], "command": "a", "context": { "key": "text" } },
        { "keys": ["f6"], "command": "a", "context": [{ "key": "text", "match_all": "yes" }] },
        { "keys": ["f7"], "command": "a", "context": [{ "key": "text", "when": 1 }] },
    ])", &ctx);
    CHECK(diags.find(R"(unknown context key "selection_emty" (did you mean "selection_empty"?))") != std::string::npos);
    CHECK(diags.find(R"(unknown context operator "like")") != std::string::npos);
    CHECK(diags.find("invalid regex in context") != std::string::npos);
    CHECK(diags.find("regex operator needs a string") != std::string::npos);
    CHECK(diags.find(R"("context" must be an array)") != std::string::npos);
    CHECK(diags.find(R"("match_all" must be a boolean)") != std::string::npos);
    CHECK(diags.find(R"(unknown context field "when")") != std::string::npos);
    CHECK(k.size() == 1);  // отвергнуты все, кроме f7 (лишнее поле — только предупреждение)
}

TEST_CASE("contexts: settings provider and chain") {
    config::SettingsSchema schema;
    schema.add({.key = "word_wrap", .default_value = false, .description = "Wrap."});
    config::Settings settings(schema);
    const SettingsContext sctx(settings);
    Editor e("x");
    const EditorContext ectx(*e.ed);
    ContextChain chain;
    chain.add(ectx);
    chain.add(sctx);

    CHECK(*chain.evaluate({"setting.word_wrap", Op::kEqual, false, false}));
    REQUIRE(settings.set(config::Layer::kCommandLine, "word_wrap", true));
    CHECK(*chain.evaluate({"setting.word_wrap"}));
    CHECK_FALSE(*chain.evaluate({"setting.no_such_setting"}));
    CHECK(*chain.evaluate({"selection_empty"}));  // ключ редактора через цепочку
    const auto keys = chain.keys();
    CHECK(std::ranges::find(keys, "setting.word_wrap") != keys.end());
    CHECK(std::ranges::find(keys, "num_selections") != keys.end());

    Keymap k;
    CHECK(load(k, R"([{ "keys": ["f1"], "command": "a", "context": [{ "key": "setting.word_wrapp" }] }])", &chain)
              .find(R"(did you mean "setting.word_wrap"?)") != std::string::npos);
}

TEST_CASE("contexts: language and selector") {
    CHECK(scope_matches("source.python", "source.python"));
    CHECK(scope_matches("source.shell.bash", "source.shell"));
    CHECK_FALSE(scope_matches("source.c++", "source.c"));  // по целым сегментам
    CHECK(scope_matches("source.c++", "source.c, source.c++"));
    CHECK(scope_matches("source.c", " source.go ,source.c "));
    CHECK_FALSE(scope_matches("source.c", ""));

    std::optional<LanguageContext::Info> active = LanguageContext::Info{.id = "cpp", .scope = "source.c++"};
    const LanguageContext ctx([&] { return active; });
    const auto cond = [](std::string key, Op op, json::Value operand) {
        return ContextCondition{.key = std::move(key), .op = op, .operand = std::move(operand), .match_all = false};
    };
    CHECK(ctx.evaluate(cond("language", Op::kEqual, "cpp")) == true);
    CHECK(ctx.evaluate(cond("language", Op::kRegexMatch, "c|cpp")) == true);
    CHECK(ctx.evaluate(cond("selector", Op::kEqual, "source.c, source.c++")) == true);
    CHECK(ctx.evaluate(cond("selector", Op::kNotEqual, "source.python")) == true);
    CHECK(ctx.evaluate(cond("selector", Op::kRegexContains, "c\\+\\+")) == true);
    CHECK(ctx.evaluate(cond("word_wrap", Op::kEqual, true)) == std::nullopt);  // не наш ключ
    active = LanguageContext::Info{};
    CHECK(ctx.evaluate(cond("language", Op::kEqual, "plain")) == true);
    CHECK(ctx.evaluate(cond("selector", Op::kEqual, "text.plain")) == true);
    active.reset();  // редактора нет
    CHECK(ctx.evaluate(cond("language", Op::kEqual, "plain")) == false);
}

TEST_CASE("contexts: shortcut of a command, with conditional bindings that hold now") {
    StateContext state;
    bool tree_focused = false;
    state.add("sidebar_has_focus", [&] { return json::Value(tree_focused); });
    Keymap k;
    CHECK(load(k, R"([
        { "keys": ["ctrl+k", "ctrl+r"], "command": "file.rename" },
        { "keys": ["f2"], "command": "file.rename", "context": [{ "key": "sidebar_has_focus" }] },
    ])", &state).empty());
    CHECK(k.shortcut_for("file.rename") == "ctrl+k ctrl+r");            // строка меню: без условий
    CHECK(k.shortcut_for("file.rename", {}, &state) == "ctrl+k ctrl+r");  // F2 сейчас не действует
    tree_focused = true;
    CHECK(k.shortcut_for("file.rename", {}, &state) == "f2");             // контекстное меню дерева
}
