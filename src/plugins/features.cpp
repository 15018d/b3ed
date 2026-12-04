// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "plugins/features.hpp"
#include <algorithm>
#include <array>

namespace b3ed::plugins {
namespace {
constexpr auto kFeatures = std::to_array<Feature>({
    {"activation.extensions", "Deferred activation by filename extension"},
    {"activation.languages", "Deferred activation by document language"},
    {"editor.commands", "Editor command requests with source context checks"},
    {"editor.completions", "Snapshot-bound native completion lists and snippet insertion"},
    {"editor.decorations", "Owned document range decorations"},
    {"editor.edits", "Atomic edits against the source document snapshot"},
    {"editor.selection_text", "Bounded selection text and local edits in large document snapshots"},
    {"editor.selections", "Directed byte ranges with the primary selection in document snapshots"},
    {"events.documents", "Document open, save, change and close events"},
    {"files.read_text", "Cancellable bounded UTF-8 file reads"},
    {"files.write_text", "Cancellable UTF-8 file creation and checked replacement"},
    {"http.request", "Cancellable bounded HTTP(S) text requests"},
    {"json", "Bounded JSON codec with explicit array, object and null types"},
    {"process.run", "Cancellable external processes with bounded input and output"},
    {"resources.color_themes", "Declarative color theme contributions"},
    {"resources.icon_themes", "Declarative file icon and font contributions"},
#if B3ED_WITH_TOOLS
    {"resources.language_packages", "Declarative languages using builtin grammars"},
#endif
    {"settings.scoped", "Declared application, window and resource settings"},
    {"tasks", "Owned cooperative tasks with source snapshots and cancellation"},
    {"tasks.sleep", "Nonblocking timer waits within task work"},
    {"ui.document_views", "Owned structured document previews with source navigation"},
    {"ui.forms", "Owned native forms with fields and declared command actions"},
    {"ui.menus", "Declarative menu actions with resource targets and document opening"},
    {"ui.panels", "Owned readonly text output panels"},
    {"ui.quick_pick", "Asynchronous filtered selection with a callback"},
});
static_assert(std::ranges::is_sorted(kFeatures, {}, &Feature::id));
}
std::span<const Feature> available_features() noexcept { return kFeatures; }
bool has_feature(std::string_view id) noexcept {
    return std::ranges::find(kFeatures, id, &Feature::id) != kFeatures.end();
}
Status check_required_features(std::span<const std::string> required) {
    std::string missing;
    for (const auto& id : required) if (!has_feature(id)) {
        if (!missing.empty()) missing += ", ";
        missing += id;
    }
    if (!missing.empty()) return Error{0, "Required API features unavailable: " + missing};
    return {};
}
}  // namespace b3ed::plugins
