// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Настоящий пример Notes в Lua VM; ответы диска задаются на границе continuation.
#include <doctest/doctest.h>
#include <memory>
#include "platform/fs.hpp"
#include "plugins/effects.hpp"
#include "plugins/file_write.hpp"
#include "plugins/runtime.hpp"
#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::plugins;

namespace {
struct NotesVM {
    test::TempDir dir;
    std::unique_ptr<Runtime> runtime;
    std::string text = "draft é🙂\n";
    std::int64_t buffer = 1;
    std::int64_t token = 0;
    std::string path;

    NotesVM() : path(fs::to_utf8(dir.path() / "note.txt")) {
        const auto root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "examples/plugins/notes";
        const auto source = fs::read_file(root / "plugin.json"); REQUIRE(source);
        auto manifest = parse_manifest(*source); REQUIRE(manifest); manifest->root = root;
        runtime = std::make_unique<Runtime>(std::move(*manifest));
        REQUIRE(call("activate").find("ok")->as_bool() == true);
    }
    json::Value call(std::string method, std::string name = {}, json::Value args = json::Object{},
                     const json::Value* io = nullptr) const {
        json::Object settings; settings.set("path", path);
        json::Object context; context.set("buffer", buffer); context.set("version", 0); context.set("text", text);
        context.set("path", ""); context.set("settings", std::move(settings)); context.set("read_only", false);
        json::Object request; request.set("method", std::move(method)); request.set("name", std::move(name));
        request.set("args", std::move(args)); request.set("context", std::move(context)); request.set("token", token);
        if (io) request.set("io_result", *io);
        return runtime->call(request);
    }
    Effects effects(const json::Value& result) const {
        const auto plan = plan_effects(result, text);
        REQUIRE_MESSAGE(plan, json::write(result)); return *plan;
    }
    json::Value step(const json::Value* io = nullptr) const {
        auto result = call("task_step", {}, json::Object{}, io);
        for (int i = 0; i < 100 && result.find("task_pending") &&
             !result.find("task_read_file") && !result.find("task_write_file"); ++i)
            result = call("task_step");
        return result;
    }
    json::Value start(std::string name, json::Value args = json::Object{}) {
        const auto plan = effects(call("command", std::move(name), std::move(args)));
        REQUIRE(plan.tasks.size() == 1); token = plan.tasks.front().token;
        return step();
    }
    Effects finish(std::string_view reply) const {
        const auto value = json::parse(reply); REQUIRE(value); return effects(step(&*value));
    }
    void load() {
        REQUIRE(start("load").find("task_read_file"));
        const auto plan = finish(R"({"ok":true,"text":"disk é🙂\n"})");
        REQUIRE(plan.edits.size() == 1); CHECK(plan.edits.front().text == "disk é🙂\n");
        CHECK(plan.status == "Note loaded");
    }
    void expect_write(std::string_view expected) {
        const auto waiting = start("save");
        const auto* write = waiting.find("task_write_file"); REQUIRE(write);
        const auto request = parse_write_operation(*write); REQUIRE(request);
        REQUIRE(request->expected_text); CHECK(request->expected_text.value_or("") == expected);
        CHECK(request->text == text);
    }
};
}

TEST_CASE("notes example: saves compare with the loaded baseline and advance it only after success") {
    NotesVM vm; vm.load(); vm.text = "changed\n";
    vm.expect_write("disk é🙂\n"); CHECK(vm.finish(R"({"ok":true,"publication":"complete"})").status == "Note saved");
    vm.text = "changed again\n"; vm.expect_write("changed\n");
    CHECK(vm.finish(R"({"ok":false,"publication":"none","error":{"code":"conflict","message":"external","system_code":0}})").status.starts_with("Note save failed (conflict)"));
    vm.expect_write("changed\n");
}

TEST_CASE("notes example: bindings retain their target and belong to individual buffers") {
    NotesVM vm; vm.load(); const auto original_path = vm.path; vm.path += ".other";
    const auto waiting = vm.start("save"); const auto* write = waiting.find("task_write_file"); REQUIRE(write);
    const auto request = parse_write_operation(*write); REQUIRE(request);
    CHECK(fs::to_utf8(request->path) == original_path);
    REQUIRE(vm.finish(R"({"ok":true,"publication":"complete"})").status == "Note saved");
    vm.buffer = 2;
    CHECK(vm.effects(vm.call("command", "save")).status == "Load or create a note in this buffer before saving");
    vm.buffer = 1; vm.expect_write(vm.text);
}

TEST_CASE("notes example: failed loads and creates preserve the previous binding") {
    NotesVM vm; vm.load(); vm.path += ".other";
    REQUIRE(vm.start("load").find("task_read_file"));
    CHECK(vm.finish(R"({"ok":false,"error":{"code":"io","message":"missing","system_code":0}})").edits.empty());
    REQUIRE(vm.start("create").find("task_write_file"));
    CHECK(vm.finish(R"({"ok":false,"publication":"none","error":{"code":"exists","message":"exists","system_code":0}})").status.starts_with("Note create failed (exists)"));
    vm.expect_write("disk é🙂\n");
}

TEST_CASE("notes example: successful creation binds the snapshot and uncertain publication clears it") {
    NotesVM vm;
    REQUIRE(vm.start("create").find("task_write_file"));
    CHECK(vm.finish(R"({"ok":true,"publication":"complete"})").status == "Note created");
    const auto before = vm.text; vm.text = "new"; vm.expect_write(before);
    CHECK(vm.finish(R"({"ok":false,"publication":"unknown","error":{"code":"timeout","message":"timeout","system_code":0}})").status.starts_with("Note save failed (timeout)"));
    CHECK(vm.effects(vm.call("command", "save")).tasks.empty());
}

TEST_CASE("notes example: dropping a pending load cannot bind a note and closing releases its baseline") {
    NotesVM vm; REQUIRE(vm.start("load").find("task_read_file"));
    REQUIRE(vm.call("task_drop").find("ok")->as_bool() == true);
    CHECK(vm.effects(vm.call("command", "save")).tasks.empty());
    vm.load(); REQUIRE(vm.call("event", "document_closed").find("ok")->as_bool() == true);
    CHECK(vm.effects(vm.call("command", "save")).tasks.empty());
}

TEST_CASE("notes example: empty notes and relative paths with explicit bases preserve exact bytes") {
    NotesVM vm; vm.text.clear();
    json::Object args; args.set("path", "note é.txt"); args.set("base", fs::to_utf8(vm.dir.path()));
    REQUIRE(vm.start("create", std::move(args)).find("task_write_file"));
    CHECK(vm.finish(R"({"ok":true,"publication":"complete"})").status == "Note created");
    vm.text = "\xef\xbb\xbf\r\n"; vm.text += '\0'; vm.expect_write("");
}

TEST_CASE("notes example: input limits reject work before starting a task") {
    NotesVM vm; vm.path.clear();
    CHECK(vm.effects(vm.call("command", "load")).tasks.empty());
    vm.text.resize(131073, 'x');
    CHECK(vm.effects(vm.call("command", "create")).status == "Notes supports buffers up to 128 KiB");
}
TEST_CASE("notes example: interactive form exposes only its declared note commands") {
    NotesVM vm;
    const auto plan = vm.effects(vm.call("command", "open")); REQUIRE(plan.panels.size() == 1); REQUIRE(plan.panels.front().form);
    const auto& form = *plan.panels.front().form; REQUIRE(form.fields.size() == 1); CHECK(form.fields.front().text == vm.path);
    REQUIRE(form.actions.size() == 3); CHECK(form.actions[0].command == "load"); CHECK(form.actions[1].command == "create"); CHECK(form.actions[2].command == "save");
}
TEST_CASE("notes example: editing the form path cannot silently redirect a bound save") {
    NotesVM vm; vm.load(); json::Object args; args.set("path", vm.path + ".different");
    const auto rejected = vm.effects(vm.call("command", "save", args)); CHECK(rejected.tasks.empty());
    CHECK(rejected.status == "Load or create the selected path before saving");
    vm.expect_write("disk é🙂\n");
}

TEST_CASE("notes example: pending loads cannot exceed the baseline cache and closing releases a slot") {
    NotesVM vm;
    for (int i = 1; i <= 15; ++i) { vm.buffer = i; vm.load(); }
    vm.buffer = 16; REQUIRE(vm.start("load").find("task_read_file")); const auto earlier = vm.token;
    vm.buffer = 17; REQUIRE(vm.start("load").find("task_read_file")); const auto later = vm.token;
    vm.buffer = 18; REQUIRE(vm.start("create").find("task_write_file")); const auto creation = vm.token;
    vm.token = earlier;
    CHECK(vm.finish(R"({"ok":true,"text":"sixteen"})").status == "Note loaded");
    vm.token = later;
    const auto full = vm.finish(R"({"ok":true,"text":"seventeen"})");
    CHECK(full.edits.empty()); CHECK(full.status == "Close a bound note buffer before opening another (limit: 16)");
    vm.token = creation;
    CHECK(vm.finish(R"({"ok":true,"publication":"complete"})").status ==
          "Note created on disk; close a bound note buffer and load this file to bind it");
    CHECK(vm.effects(vm.call("command", "save")).tasks.empty());
    CHECK(vm.effects(vm.call("command", "create")).tasks.empty());
    vm.buffer = 1; REQUIRE(vm.call("event", "document_closed").find("ok")->as_bool() == true);
    vm.buffer = 17; vm.load();
}
