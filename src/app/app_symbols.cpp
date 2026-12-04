// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Переход к символам текущего документа: фоновый разбор, палитра и история окна.
#include <charconv>

#include "app/editor_app.hpp"

namespace b3ed::app {
void EditorApp::open_goto_symbol() {
    const auto origin = navigation_point();
    Buffer* buffer = active_buffer();
    if (!origin || !buffer) return;
    const auto id = detect_language(*buffer);
    if (!id) {
        set_status("No symbol navigation for this syntax", false);
        return;
    }
    const auto language = compiled_language(*id);
    if (!language || !language->symbol_query()) {
        set_status("No symbol navigation for this syntax", false);
        return;
    }
    if (buffer->document().text().size() > kMaxHighlightSize) {
        set_status("File is too large for symbol navigation", false);
        return;
    }
    close_popups();
    auto const picker = std::make_shared<SymbolPicker>();
    picker->buffer = buffer->id();
    picker->origin = *origin;
    picker->parser =
        std::make_unique<syntax::Highlighter>(syntax_service(), language, buffer->document_ptr(), true);
    ui::QuickPanelSpec spec;
    spec.name = "goto_symbol";
    spec.placeholder = "Go to symbol in " + buffer->name();
    spec.empty_text = "Indexing symbols...";
    spec.items = [picker](std::string_view query) {
        std::vector<ui::QuickItem> items;
        if (!picker->published || !picker->parser->symbols_current()) return items;
        const auto& entries = picker->parser->symbols().entries;
        items.reserve(entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto& symbol = entries[i];
            auto detail = std::string(syntax::symbol_kind_label(symbol.kind));
            if (!symbol.container.empty()) detail += " · " + symbol.container;
            items.push_back({
                .id = std::to_string(i),
                .label = symbol.name,
                .detail = std::move(detail),
                .hint = std::to_string(symbol.line + 1),
            });
        }
        ui::bounded_fuzzy_filter(items, query);
        return items;
    };
    spec.on_accept = [this, picker](const ui::QuickItem* item, std::string_view) {
        const Buffer* source = workspace_.find(picker->buffer);
        const auto source_id = source ? detect_language(*source) : std::nullopt;
        const auto source_language = source_id ? compiled_language(*source_id) : nullptr;
        if (!source || source != active_buffer() || !source_language ||
            &picker->parser->language() != source_language.get())
            return ui::QuickAccept::kClose;
        if (!picker->published || !picker->parser->symbols_current() ||
            source->document().version() != picker->version) {
            quick_->set_message("Document changed; updating symbols...", false);
            return ui::QuickAccept::kKeepOpen;
        }
        if (!item) return ui::QuickAccept::kKeepOpen;
        std::size_t index = 0;
        const auto [end, error] =
            std::from_chars(item->id.data(), item->id.data() + item->id.size(), index);
        const auto& entries = picker->parser->symbols().entries;
        if (error != std::errc{} || end != item->id.data() + item->id.size() ||
            index >= entries.size())
            return ui::QuickAccept::kKeepOpen;
        const auto offset = entries[index].selection.start;
        defer([this, origin = picker->origin, version = picker->version, offset] {
            const Buffer* current = workspace_.find(origin.buffer);
            const auto place = navigation_point();
            if (!current || current->document().version() != version || !place ||
                place->buffer != origin.buffer || place->view != origin.view)
                return;
            NavigationRequest request;
            request.origin = *place;
            request.target = *place;
            request.target.selections = SelectionSet(Selection::caret(offset));
            start_navigation(std::move(request));
        });
        return ui::QuickAccept::kClose;
    };
    show_quick_panel(std::move(spec));
    symbol_picker_ = picker;
}
void EditorApp::symbols_poll() {
    if (!symbol_picker_) return;
    if (!quick_->is_open() || quick_->name() != "goto_symbol") {
        symbol_picker_.reset();
        return;
    }
    auto& picker = *symbol_picker_;
    const Buffer* buffer = workspace_.find(picker.buffer);
    const auto id = buffer ? detect_language(*buffer) : std::nullopt;
    const auto language = id ? compiled_language(*id) : nullptr;
    if (!buffer || active_buffer() != buffer || !language ||
        &picker.parser->language() != language.get() ||
        buffer->document().text().size() > kMaxHighlightSize) {
        close_overlay();
        return;
    }
    picker.parser->poll();
    if (!picker.parser->symbols_current()) {
        if (picker.published) {
            picker.published = false;
            quick_->set_empty_text("Updating symbols...");
            quick_->refresh();
        }
        return;
    }
    if (picker.published && picker.revision == picker.parser->revision()) return;
    picker.version = buffer->document().version();
    picker.revision = picker.parser->revision();
    picker.published = true;
    quick_->set_empty_text("No matching symbols");
    quick_->set_message(
        picker.parser->symbols().truncated ? "Symbol limit reached; showing a partial list" : "",
        false);
    quick_->refresh();
}
}  // namespace b3ed::app
