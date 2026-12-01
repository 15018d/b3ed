// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Проверяем индексированный поиск против независимого полного перебора привязок.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <ranges>

#include "ui/contexts.hpp"
#include "ui/keymap.hpp"

using namespace b3ed;
using namespace b3ed::ui;
namespace {
platform::KeyEvent event(KeyChord chord) {
    return {.key = chord.key, .ch = chord.ch, .mods = chord.mods};
}
KeyChord chord(std::string_view text) {
    const auto parsed = parse_chord(text);
    REQUIRE(parsed);
    return *parsed;
}
Keymap::Match flat_feed(const Keymap& map, std::vector<KeyChord>& pending,
                        const platform::KeyEvent& input, const ContextProvider* context) {
    if (!input.down || input.key == platform::Key::Unknown) return {};
    const bool had_prefix = !pending.empty();
    pending.push_back({input.key, input.key == platform::Key::Char ? input.ch : 0, input.mods});
    const Binding* complete = nullptr;
    bool prefix = false;
    for (const auto& binding : map.bindings()) {
        if (binding.keys.size() < pending.size() ||
            !std::equal(pending.begin(), pending.end(), binding.keys.begin()) ||
            !conditions_hold(binding.context, context))
            continue;
        if (binding.keys.size() == pending.size())
            complete = &binding;
        else
            prefix = true;
    }
    if (prefix) return {Keymap::Match::Kind::kPrefix};
    pending.clear();
    if (complete) return {Keymap::Match::Kind::kCommand, complete};
    return {Keymap::Match::Kind::kNone, nullptr, had_prefix};
}
std::optional<std::string> flat_shortcut(const Keymap& map, std::string_view command,
                                         const json::Object& args, const ContextProvider* context) {
    for (const auto& binding : std::views::reverse(map.bindings())) {
        if (binding.command != command || binding.args != args ||
            !conditions_hold(binding.context, context))
            continue;
        std::vector<KeyChord> pending;
        Keymap::Match result;
        for (const auto& key : binding.keys) result = flat_feed(map, pending, event(key), context);
        if (result.binding && result.binding->command == command && result.binding->args == args)
            return format_keys(binding.keys);
    }
    return std::nullopt;
}
}  // namespace

TEST_CASE("keymap index: edits, unbinding, copies and moves do not leave stale candidates") {
    Keymap map;
    REQUIRE(map.bind("ctrl+a", "first"));
    CHECK(map.feed(event(chord("ctrl+a"))).binding->command == "first");
    REQUIRE(map.bind("ctrl+b", "second"));
    CHECK(map.shortcut_for("second") == "ctrl+b");
    map.bind(Binding{{chord("ctrl+a")}, "", {}});
    CHECK(map.feed(event(chord("ctrl+b"))).binding->command == "second");
    CHECK_FALSE(map.shortcut_for("first"));
    CHECK(map.feed(event(chord("ctrl+a"))).kind == Keymap::Match::Kind::kNone);
    Keymap copy = map;
    REQUIRE(copy.bind("ctrl+b", "changed"));
    CHECK(map.feed(event(chord("ctrl+b"))).binding->command == "second");
    CHECK(copy.feed(event(chord("ctrl+b"))).binding->command == "changed");
    Keymap moved = std::move(copy);
    CHECK(moved.shortcut_for("changed") == "ctrl+b");
    REQUIRE(copy.bind("ctrl+c", "reused"));
    CHECK(copy.feed(event(chord("ctrl+c"))).binding->command == "reused");
    map = moved;
    CHECK(map.feed(event(chord("ctrl+b"))).binding->command == "changed");
    moved = Keymap{};
    CHECK_FALSE(moved.shortcut_for("changed"));
    std::vector<std::string> diagnostics;
    REQUIRE(
        map.load_json(R"([{"keys":["ctrl+b"],"command":"loaded"}])", "test", nullptr, diagnostics));
    CHECK(map.feed(event(chord("ctrl+b"))).binding->command == "loaded");
    CHECK_FALSE(map.load_json("[broken", "test", nullptr, diagnostics));
    CHECK(map.shortcut_for("loaded") == "ctrl+b");
}

TEST_CASE("keymap index: hints do not advertise a shortcut hidden by an active longer sequence") {
    bool enabled = false;
    StateContext context;
    context.add("gate", [&] { return json::Value(enabled); });
    Keymap map;
    map.bind(Binding{{chord("ctrl+k"), chord("ctrl+u")}, "long", {}, {{.key = "gate"}}});
    // Порядок не меняет приоритет активного продолжения над одиночной командой.
    REQUIRE(map.bind("ctrl+k", "short"));
    CHECK(map.shortcut_for("short", {}, &context) == "ctrl+k");
    enabled = true;
    CHECK_FALSE(map.shortcut_for("short", {}, &context));
    CHECK(map.shortcut_for("long", {}, &context) == "ctrl+k ctrl+u");
    CHECK(map.feed(event(chord("ctrl+k")), &context).kind == Keymap::Match::Kind::kPrefix);
    enabled = false;
    const auto changed = map.feed(event(chord("ctrl+u")), &context);
    CHECK(changed.kind == Keymap::Match::Kind::kNone);
    CHECK(changed.cancelled_sequence);
    CHECK(map.shortcut_for("short", {}, &context) == "ctrl+k");
}

TEST_CASE("keymap index: dynamic lookup matches a flat model through randomized changes") {
    Keymap map;
    std::vector<KeyChord> pending;
    bool gate = false;
    StateContext context;
    context.add("gate", [&] { return json::Value(gate); });
    std::uint32_t seed = 0xB3ED;
    const auto random = [&] {
        seed ^= seed << 13U;
        seed ^= seed >> 17U;
        seed ^= seed << 5U;
        return seed;
    };
    const auto next_chord = [&] {
        return KeyChord{platform::Key::Char, static_cast<char32_t>(U'a' + random() % 8U),
                        static_cast<platform::Modifiers>(random() % 4U)};
    };
    for (std::size_t iteration = 0; iteration < 3000; ++iteration) {
        CAPTURE(iteration);
        gate = (random() % 2U) != 0;
        if (iteration < 100 || iteration % 7 == 0) {
            Binding binding;
            const auto length = 1U + random() % 3U;
            for (std::uint32_t i = 0; i < length; ++i) binding.keys.push_back(next_chord());
            binding.command = "command." + std::to_string(random() % 9U);
            binding.args.set("slot", static_cast<std::int64_t>(random() % 3U));
            if (random() % 3U == 0)
                binding.context.push_back({.key = "gate", .operand = (random() % 2U) != 0});
            if (random() % 7U == 0) binding.command.clear();
            map.bind(std::move(binding));
        }
        if (iteration % 67 == 0) {
            map.reset_pending();
            pending.clear();
        }
        auto input = event(next_chord());
        if (iteration % 13 == 0) input.down = false;
        if (iteration % 17 == 0) input.key = platform::Key::Unknown;
        const ContextProvider* provider = iteration % 19 == 0 ? nullptr : &context;
        const auto expected = flat_feed(map, pending, input, provider);
        const auto actual = map.feed(input, provider);
        CHECK(actual.kind == expected.kind);
        CHECK(actual.binding == expected.binding);
        CHECK(actual.cancelled_sequence == expected.cancelled_sequence);
        CHECK(map.pending() == pending);
        if (iteration % 25 == 0) {
            json::Object args;
            args.set("slot", static_cast<std::int64_t>(random() % 3U));
            const auto command = "command." + std::to_string(random() % 9U);
            CHECK(map.shortcut_for(command, args, provider) ==
                  flat_shortcut(map, command, args, provider));
        }
    }
}
