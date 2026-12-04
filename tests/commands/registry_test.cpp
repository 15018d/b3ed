// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Реестр команд и владение проверяются без UI и графической сборки.
#include <doctest/doctest.h>
#include <memory>
#include <string>
#include <vector>
#include "commands/command_registry.hpp"

using namespace b3ed;

TEST_CASE("commands: registry") {
    commands::CommandRegistry r;
    int calls = 0;
    std::string seen;
    REQUIRE(r.add({"test.inc", "Increment", false}, [&](const json::Object& args) -> Status {
        calls += static_cast<int>(args.find("by") ? args.find("by")->as_integer().value_or(1) : 1);
        return {};
    }));
    REQUIRE(r.add({"test.fail", "Fail", false}, [](const json::Object&) -> Status { return Error{0, "boom"}; }));
    REQUIRE(r.add({"test.loop", "Loop", false}, [&](const json::Object&) { return r.execute("test.loop"); }));
    CHECK_FALSE(r.add({"test.inc", "Dup", false}, [](const json::Object&) { return Status{}; }));
    CHECK_FALSE(r.add({"", "Empty", false}, [](const json::Object&) { return Status{}; }));

    Connection c = r.on_executed().connect([&](std::string_view name, const json::Object&) { seen = name; });
    json::Object args;
    args.set("by", 5);
    REQUIRE(r.execute("test.inc", args));
    REQUIRE(r.execute("test.inc"));
    CHECK(calls == 6);
    CHECK(seen == "test.inc");

    const Status unknown = r.execute("test.icn");
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error().message == R"(unknown command "test.icn" (did you mean "test.inc"?))");
    CHECK_FALSE(r.execute("test.fail"));
    CHECK(seen == "test.inc");  // неуспешная команда не попадает в журнал
    const Status loop = r.execute("test.loop");  // защита от бесконечной рекурсии
    REQUIRE_FALSE(loop);
    CHECK(loop.error().message.find("recursion is too deep") != std::string::npos);

    REQUIRE(r.all().size() == 3);
    CHECK(r.all()[0]->name == "test.fail");  // по имени
    CHECK(r.remove("test.fail"));
    CHECK_FALSE(r.find("test.fail"));
    REQUIRE(r.add({"test.remove", "Remove", false}, [&](const json::Object&) -> Status { r.remove("test.remove"); return {}; }));
    const auto* entry = r.find("test.remove");
    REQUIRE(entry);
    REQUIRE(r.execute(entry->name));
    CHECK(seen == "test.remove");
}

TEST_CASE("commands: owner cleanup preserves independent and permanent registrations") {
    commands::CommandRegistry registry;
    const auto handler = [](const json::Object&) { return Status{}; };
    REQUIRE(registry.add({"editor.save", "Save", false}, handler));
    REQUIRE(registry.add({"extension.first", "First", false, "plugin:first"}, handler));
    REQUIRE(registry.add({"extension.second", "Second", false, "plugin:first"}, handler));
    REQUIRE(registry.add({"extension.sibling", "Sibling", false, "plugin:first.other"}, handler));
    CHECK_FALSE(registry.add({"editor.save", "Collision", false, "plugin:first"}, handler));
    CHECK_FALSE(registry.add({"extension.first", "Collision", false, "plugin:first.other"}, handler));
    CHECK(registry.remove_owner("") == 0);
    CHECK(registry.remove_owner("plugin:missing") == 0);
    CHECK(registry.remove_owner("plugin:first") == 2);
    CHECK(registry.remove_owner("plugin:first") == 0);
    CHECK_FALSE(registry.find("extension.first"));
    CHECK_FALSE(registry.find("extension.second"));
    CHECK_FALSE(registry.execute("extension.first"));
    REQUIRE(registry.find("editor.save"));
    CHECK(registry.find("editor.save")->owner.empty());
    REQUIRE(registry.find("extension.sibling"));
    CHECK(registry.find("extension.sibling")->owner == "plugin:first.other");
    CHECK(registry.all().size() == 2);
    CHECK(registry.execute("editor.save"));
    CHECK(registry.execute("extension.sibling"));
    REQUIRE(registry.add({"extension.first", "Reloaded", false, "plugin:first"}, handler));
    CHECK(registry.find("extension.first")->title == "Reloaded");
    CHECK(registry.remove_owner("plugin:first") == 1);
}

TEST_CASE("commands: owner cleanup accepts an id borrowed from a command description") {
    commands::CommandRegistry registry;
    const auto handler = [](const json::Object&) { return Status{}; };
    const std::string owner(256, 'x');
    REQUIRE(registry.add({"first", "First", false, owner}, handler));
    REQUIRE(registry.add({"second", "Second", false, owner}, handler));
    const auto* info = registry.find("first");
    REQUIRE(info);
    CHECK(registry.remove_owner(info->owner) == 2);
    CHECK(registry.all().empty());
}

TEST_CASE("commands: removing an executing owner retains the call and supports replacement") {
    commands::CommandRegistry registry;
    auto lifetime = std::make_shared<int>(0);
    const std::weak_ptr<int> weak = lifetime;
    int calls = 0;
    std::vector<std::string> executed;
    const auto connection = registry.on_executed().connect([&](std::string_view name, const json::Object& args) {
        executed.emplace_back(name);
        CHECK(args.find("value")->as_integer() == 7);
    });
    REQUIRE(registry.add({"run", "Old", false, "old"}, [&, lifetime](const json::Object&) -> Status {
        CHECK(registry.remove_owner("old") == 2);
        CHECK_FALSE(weak.expired());
        ++*lifetime;
        return registry.add({"run", "New", false, "new"}, [&](const json::Object&) -> Status {
            ++calls;
            return {};
        });
    }));
    REQUIRE(registry.add({"other", "Other", false, "old"}, [](const json::Object&) { return Status{}; }));
    lifetime.reset();
    const auto* info = registry.find("run");
    REQUIRE(info);
    json::Object args; args.set("value", 7);
    REQUIRE(registry.execute(info->name, args));
    CHECK(weak.expired());
    REQUIRE(registry.find("run"));
    CHECK(registry.find("run")->owner == "new");
    CHECK_FALSE(registry.find("other"));
    REQUIRE(registry.execute("run", args));
    CHECK(calls == 1);
    CHECK(executed == std::vector<std::string>{"run", "run"});
}

