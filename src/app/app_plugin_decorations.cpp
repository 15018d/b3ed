// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Только исходный документ и его версия: оформление не меняет фокус и выделения.
#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::apply_plugin_decorations(const plugins::Update& source, std::span<const plugins::DecorationOperation> operations) {
    const auto* id = source.context.find("buffer");
    const auto* version = source.context.find("version");
    const auto* path = source.context.find("path");
    const auto buffer_id = id ? id->as_integer().value_or(0) : 0;
    auto* buffer = buffer_id > 0 ? workspace_.find(static_cast<std::uint64_t>(buffer_id)) : nullptr;
    if (!buffer || !version || !std::cmp_equal(buffer->document().version(), version->as_integer().value_or(-1)) ||
        !path || *path != json::Value(buffer->path() ? fs::to_utf8(*buffer->path()) : "")) {
        plugin_log(source.plugin + ": document changed; decorations discarded", true); return;
    }
    const auto status = plugin_decorations_.apply(source.plugin, buffer->id(), buffer->document_ptr(), operations);
    if (!status) plugin_log(source.plugin + ": " + status.error().message, true);
}
void EditorApp::refresh_plugin_decorations(std::uint64_t buffer) {
    const auto* target = workspace_.find(buffer);
    if (!target) return;
    const auto snapshot = plugin_decorations_.snapshot(buffer);
    for (auto* view : views_of(*target)) view->controller().set_decorations(snapshot);
}
}  // namespace b3ed::app
