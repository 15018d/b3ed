// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Замеры поиска клавиш и подсказок без окна. Выводим загрузку, холодный индекс и прогретый поиск
// отдельно.
#include <chrono>
#include <cstdio>

#include "ui/keymap.hpp"

namespace {
using namespace b3ed;
using namespace b3ed::ui;
using Clock = std::chrono::steady_clock;
class Context final : public ContextProvider {
public:
    std::optional<bool> evaluate(const ContextCondition& condition) const override {
        return test_condition(condition, json::Value(condition.key == "editor_has_focus"));
    }
    std::vector<std::string> keys() const override { return {}; }
};
template <class Fn>
void measure(const char* label, std::size_t iterations, Fn operation) {
    for (int i = 0; i < 128; ++i) (void)operation();
    std::size_t checksum = 0;
    const auto start = Clock::now();
    for (std::size_t i = 0; i < iterations; ++i) checksum += operation();
    const auto elapsed = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
    std::printf("%s: %.1f ns/op (%zu calls, checksum %zu)\n", label,
                elapsed / static_cast<double>(iterations), iterations, checksum);
}
}  // namespace
int main() {
    Context context;
    const auto start = Clock::now();
    Keymap defaults = default_keymap();
    std::printf("default load, %zu bindings: %.3f ms\n", defaults.size(),
                std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    measure("default/unbound", 100000, [&] {
        return 1U + static_cast<unsigned>(
                        defaults.feed({.key = platform::Key::Char, .ch = U'z'}, &context).kind);
    });
    measure("default/bound", 100000, [&] {
        return 1U +
               static_cast<unsigned>(defaults.feed({.key = platform::Key::Right}, &context).kind);
    });
    measure("default/hint", 100000,
            [&] { return 1U + defaults.shortcut_for("app.quit", {}, &context).has_value(); });
    Keymap custom;
    const auto setup = Clock::now();
    for (std::size_t i = 0; i < 4096; ++i) {
        custom.bind(Binding{
            {{platform::Key::Char, static_cast<char32_t>(U'\uE000' + i), platform::kModCtrl}},
            "custom." + std::to_string(i),
            {}});
    }
    std::printf("custom setup, %zu bindings: %.3f ms\n", custom.size(),
                std::chrono::duration<double, std::milli>(Clock::now() - setup).count());
    const auto cold = Clock::now();
    const auto absent = custom.feed({.key = platform::Key::F12});
    if (absent.kind != Keymap::Match::Kind::kNone) return 1;
    std::printf("custom cold lookup: %.3f ms\n",
                std::chrono::duration<double, std::milli>(Clock::now() - cold).count());
    measure("custom/unbound", 20000, [&] {
        return 1U + static_cast<unsigned>(custom.feed({.key = platform::Key::F12}).kind);
    });
    measure("custom/bound", 20000, [&] {
        return 1U + static_cast<unsigned>(custom
                                              .feed({.key = platform::Key::Char,
                                                     .ch = U'\uE800',
                                                     .mods = platform::kModCtrl})
                                              .kind);
    });
    measure("custom/hint", 20000, [&] { return 1U + custom.shortcut_for("custom.0").has_value(); });
    measure("custom/missing-hint", 20000,
            [&] { return 1U + custom.shortcut_for("missing").has_value(); });
}
