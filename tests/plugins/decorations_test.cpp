// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include <doctest/doctest.h>
#include "plugins/decorations.hpp"
#include "plugins/effects.hpp"
#include "plugins/runtime.hpp"
#include "tests/temp_dir.hpp"
#include <fstream>

using namespace b3ed;
using namespace b3ed::plugins;
namespace {
DecorationOperation operation(std::string id = "marks", std::size_t count = 1) {
    DecorationOperation result; result.id = std::move(id);
    for (std::size_t i = 0; i < count; ++i) result.ranges.push_back({{i, i + 1}});
    return result;
}
Status apply(DecorationStore& store, std::string_view owner, std::uint64_t buffer,
             const std::shared_ptr<Document>& document, DecorationOperation op = operation()) {
    return store.apply(owner, buffer, document, std::span(&op, 1));
}
json::Value request(std::string method, json::Value args = json::Object{}) {
    json::Object value; value.set("method", std::move(method)); value.set("name", "test");
    value.set("context", json::Object{}); value.set("args", std::move(args)); return value;
}
}

TEST_CASE("plugin decorations: strict descriptors, sorted ranges and empty Lua tables") {
    auto value = json::parse(R"({"id":"marks","style":"underline","color":"warning","ranges":[{"start":4,"finish":6},{"start":0,"finish":2}]})"); REQUIRE(value);
    auto parsed = parse_decorations(*value); REQUIRE(parsed); REQUIRE(parsed->ranges.size() == 2);
    CHECK(parsed->ranges[0].range == TextRange{0, 2});
    CHECK(parsed->ranges[1].style == DecorationStyle::Underline); CHECK(parsed->ranges[1].color == DecorationColor::Warning);
    for (const auto input : {R"({"id":"marks","ranges":[]})", R"({"id":"marks","ranges":{}})"}) {
        value = json::parse(input); REQUIRE(value); parsed = parse_decorations(*value); REQUIRE(parsed); CHECK(parsed->ranges.empty());
    }
    value = json::parse(R"({"id":"marks"})"); REQUIRE(value); CHECK(parse_decorations(*value, true)); CHECK_FALSE(parse_decorations(*value));
    for (const auto input : {"[]", "{}", R"({"id":"../marks","ranges":[]})", R"({"id":"marks","style":"outline","ranges":[]})",
        R"({"id":"marks","color":"#ff0000","ranges":[]})", R"({"id":"marks","style":1,"ranges":[]})",
        R"({"id":"marks","ranges":[{"start":0,"finish":0}]})", R"({"id":"marks","ranges":[{"start":-1,"finish":2}]})",
        R"({"id":"marks","ranges":[{"start":0.0,"finish":2}]})",
        R"({"id":"marks","ranges":[{"finish":2}]})", R"({"id":"marks","ranges":[{"start":0}]})",
        R"({"id":"marks","ranges":[{"start":null,"finish":2}]})", R"({"id":"marks","ranges":[{"start":0,"finish":"2"}]})", R"({"id":"marks","ranges":[{"start":0,"finish":2,"text":"x"}]})",
        R"({"id":"marks","ranges":[{"start":0,"finish":2},{"start":1,"finish":3}]})", R"({"id":"marks","ranges":[],"extra":true})"}) {
        value = json::parse(input); REQUIRE(value); CHECK_FALSE(parse_decorations(*value));
    }
    json::Object many; many.set("id", "marks"); json::Array ranges;
    for (int i = 0; i < 513; ++i) { json::Object range; range.set("start", i); range.set("finish", i + 1); ranges.emplace_back(std::move(range)); }
    many.set("ranges", std::move(ranges)); CHECK_FALSE(parse_decorations(many)); CHECK_FALSE(parse_decorations(many, true));
}

TEST_CASE("plugin decorations: ownership, replacement and documents are independent") {
    DecorationStore store; auto document = std::make_shared<Document>("abc");
    document->set_read_only(true);
    REQUIRE(apply(store, "one", 1, document)); REQUIRE(apply(store, "two", 1, document)); REQUIRE(apply(store, "one", 2, document));
    auto old = store.snapshot(1); REQUIRE(old); CHECK(old->size() == 2);
    REQUIRE(apply(store, "one", 1, document, operation("marks", 2)));
    CHECK(store.snapshot(1)->size() == 3); CHECK(old->size() == 2); CHECK(store.snapshot(2)->size() == 1);
    REQUIRE(apply(store, "one", 1, document, operation("marks", 0)));
    CHECK(store.snapshot(1)->size() == 1); CHECK_FALSE(document->is_modified()); CHECK_FALSE(document->can_undo());
    store.remove_owner("two"); CHECK_FALSE(store.snapshot(1)); REQUIRE(store.snapshot(2));
    store.remove_owner("one"); CHECK_FALSE(store.snapshot(2)); CHECK(document->on_change().size() == 0);
}

TEST_CASE("plugin decorations: UTF-8 bounds and invalid batches preserve the original snapshot") {
    DecorationStore store; const auto document = std::make_shared<Document>("é😀x");
    auto valid = operation(); valid.ranges = {{{0, 2}}, {{2, 6}}, {{6, 7}}};
    REQUIRE(apply(store, "one", 1, document, valid)); const auto before = store.snapshot(1);
    for (const auto range : {TextRange{0, 1}, TextRange{1, 2}, TextRange{2, 4}, TextRange{7, 8}, TextRange{3, 3}}) {
        auto bad = operation("bad"); bad.ranges = {{range}};
        const std::vector<DecorationOperation> batch{operation(), bad};
        CHECK_FALSE(store.apply("one", 1, document, batch)); CHECK(store.snapshot(1) == before);
    }
    CHECK_FALSE(apply(store, "one", 1, std::make_shared<Document>("other")));
    CHECK_FALSE(apply(store, "bad/owner", 1, document)); CHECK_FALSE(apply(store, "one", 0, document));
}

TEST_CASE("plugin decorations: document edits and undo release all sets and subscriptions") {
    DecorationStore store; const auto document = std::make_shared<Document>("abc");
    std::vector<std::uint64_t> changed; store.on_changed = [&](auto id) { changed.push_back(id); };
    REQUIRE(apply(store, "one", 1, document)); REQUIRE(apply(store, "two", 1, document));
    CHECK(document->on_change().size() == 1); changed.clear();
    REQUIRE(document->insert(0, "x")); CHECK_FALSE(store.snapshot(1)); CHECK(changed == std::vector<std::uint64_t>{1});
    CHECK(document->on_change().size() == 0);
    REQUIRE(apply(store, "one", 1, document)); REQUIRE(document->undo()); CHECK_FALSE(store.snapshot(1));
    REQUIRE(apply(store, "one", 1, document)); REQUIRE(document->redo()); CHECK_FALSE(store.snapshot(1));
    REQUIRE(apply(store, "one", 1, document)); store.remove_buffer(1); CHECK(document->on_change().size() == 0);
    REQUIRE(apply(store, "one", 1, document)); store.clear(); CHECK_FALSE(store.snapshot(1)); CHECK(document->on_change().size() == 0);
}

TEST_CASE("plugin decorations: stores and snapshots do not keep documents alive") {
    DecorationStore store;
    auto document = std::make_shared<Document>("abc"); const std::weak_ptr<Document> weak = document;
    REQUIRE(apply(store, "one", 1, document)); const auto snapshot = store.snapshot(1); document.reset();
    CHECK(weak.expired()); CHECK_FALSE(store.snapshot(1)); REQUIRE(snapshot); CHECK(snapshot->size() == 1);
    document = std::make_shared<Document>("new"); REQUIRE(apply(store, "one", 1, document));
    { DecorationStore temporary; REQUIRE(apply(temporary, "two", 2, document)); CHECK(document->on_change().size() == 2); }
    CHECK(document->on_change().size() == 1);
}

TEST_CASE("plugin decorations: per-document quotas and failed batches are atomic") {
    DecorationStore store; const auto document = std::make_shared<Document>(std::string(1024, 'x'));
    REQUIRE(apply(store, "one", 1, document)); const auto before = store.snapshot(1);
    std::vector<DecorationOperation> batch;
    for (int i = 0; i < 9; ++i) batch.push_back(operation("set" + std::to_string(i)));
    CHECK_FALSE(store.apply("one", 1, document, batch)); CHECK(store.snapshot(1) == before);
    batch.clear();
    for (int i = 0; i < 4; ++i) batch.push_back(operation("set" + std::to_string(i), 512));
    CHECK_FALSE(store.apply("two", 1, document, batch)); CHECK(store.snapshot(1) == before);
    store.clear(); REQUIRE(store.apply("two", 1, document, batch)); CHECK(store.snapshot(1)->size() == 2048);
    CHECK_FALSE(apply(store, "one", 1, document));
}

TEST_CASE("plugin decorations: global and owner quotas release on removal") {
    DecorationStore store; const auto document = std::make_shared<Document>(std::string(512, 'x'));
    for (std::uint64_t i = 1; i <= 32; ++i) REQUIRE(apply(store, "one", i, document));
    CHECK_FALSE(apply(store, "one", 33, document)); store.remove_buffer(1); REQUIRE(apply(store, "one", 33, document));
    store.clear();
    for (std::uint64_t i = 1; i <= 128; ++i) REQUIRE(apply(store, "owner" + std::to_string(i), i, document));
    CHECK_FALSE(apply(store, "extra", 129, document)); store.clear();
    for (std::uint64_t i = 1; i <= 16; ++i) REQUIRE(apply(store, "owner" + std::to_string(i), i, document, operation("marks", 512)));
    CHECK_FALSE(apply(store, "extra", 17, document)); store.remove_owner("owner1"); REQUIRE(apply(store, "extra", 17, document));
}

TEST_CASE("plugin decorations: Lua stages effects, rolls back errors and rejects mixed UI in either order") {
    const test::TempDir dir;
    std::ofstream(dir.path() / "main.lua") << R"(
        b3ed.register_command('test',function(ctx,args)
            local function other()
                if args.edit then b3ed.edit({{start=0,finish=0,text='x'}}) end
                if args.command then b3ed.run_command('app.new_file') end
                if args.panel then b3ed.show_panel({id='report',title='Report'}) end
                if args.pick then b3ed.quick_pick({items={{id='a',label='A'}}},function() end) end
            end
            if args.before then other() end
            b3ed.set_decorations({id='marks',ranges={{start=0,finish=1}},style='underline',color='info'})
            b3ed.clear_decorations('old')
            if not args.before then other() end
            if args.fail then error('rollback') end
            if args.empty then b3ed.set_decorations({id='marks',ranges={}}) end
        end)
    )";
    auto manifest = parse_manifest(R"({"api_version":1,"id":"decorations","name":"Decorations","entry":"main.lua","commands":[{"name":"test","title":"Test"}]})"); REQUIRE(manifest);
    manifest->root = dir.path(); Runtime runtime(std::move(*manifest)); REQUIRE(runtime.call(request("activate")).find("ok")->as_bool() == true);
    auto plan = plan_effects(runtime.call(request("command")), "abc"); REQUIRE(plan); REQUIRE(plan->decorations.size() == 2);
    CHECK(plan->decorations[0].ranges[0].color == DecorationColor::Info); CHECK(plan->decorations[1].ranges.empty());
    for (const bool before : {false, true}) for (const auto* key : {"edit", "command", "panel", "pick", "fail"}) {
        json::Object args; args.set(key, true); args.set("before", before);
        const auto failed = runtime.call(request("command", args)); CHECK(failed.find("ok")->as_bool() == false); CHECK_FALSE(failed.find("effects"));
    }
    json::Object args; args.set("empty", true); plan = plan_effects(runtime.call(request("command", args)), "abc");
    REQUIRE(plan); CHECK(plan->decorations.size() == 3); CHECK(plan->decorations.back().ranges.empty());
}

TEST_CASE("plugin decorations: parent validates host descriptors and rejects mixed results") {
    for (const auto input : {
        R"({"ok":true,"effects":[{"type":"decorations","options":{"id":"marks","ranges":[{"start":0,"finish":1}],"color":"invalid"}}]})",
        R"({"ok":true,"effects":[{"type":"clear_decorations","options":{"id":"marks","ranges":[]}}]})",
        R"({"ok":true,"effects":[{"type":"clear_decorations","options":{"id":"marks"}},{"type":"command","name":"app.new_file","args":{}}]})",
        R"({"ok":true,"effects":[{"type":"clear_decorations","options":{"id":"marks"}},{"type":"panel","options":{"id":"report","title":"Report"}}]})"}) {
        const auto value = json::parse(input); REQUIRE(value); CHECK_FALSE(plan_effects(*value, "abc"));
    }
}
