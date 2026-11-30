// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/settings_dialog.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "ui/status_bar.hpp"

namespace b3ed::ui {
namespace {
constexpr auto kCategories = std::to_array<SettingsCategory>({
    {"appearance", "Appearance"},
    {"editing", "Editing"},
    {"files", "Files & Sessions"},
    {"tools", "Tools"},
    {"extensions", "Extensions"},
    {"menu", "Menu"},
});

std::string input_text(const json::Value& value) {
    return value.as_string() ? *value.as_string() : json::write(value, {.indent = 0});
}

std::size_t adjacent(std::size_t index, std::size_t count, int direction) {
    if (direction < 0) return index == 0 ? count - 1 : index - 1;
    return (index + 1) % count;
}
}  // namespace

std::span<const SettingsCategory> settings_categories() noexcept {
    return kCategories;
}

Result<json::Value> parse_setting_input(const config::SettingSpec& spec, std::string_view text) {
    json::Value value;
    if (spec.default_value.as_string()) {
        if (text.find_first_of("\r\n") != std::string_view::npos)
            return Error{0, "Enter a single-line value"};
        value = std::string(text);
    } else {
        const auto parsed = json::parse(text);
        if (!parsed) return Error{0, "Enter a valid number or value"};
        value = *parsed;
    }
    if (const auto error = config::SettingsSchema::validate(spec, value); !error.empty())
        return Error{0, error};
    return value;
}

SettingsDialog::SettingsDialog(const config::Settings& settings, FontMeasurer& measurer,
                               render::GlyphCache& glyphs, Clipboard& clipboard)
    : settings_(&settings),
      measurer_(&measurer),
      glyphs_(&glyphs),
      clipboard_(&clipboard),
      input_doc_(std::make_shared<Document>()) {
    input_ = add_child(std::make_unique<EditorWidget>(
        input_doc_, measurer, clipboard, glyphs,
        EditorOptions{
            .auto_indent = false,
            .scroll_margin_lines = 0,
            .scroll_beyond_last_line = false,
        },
        EditorWidgetOptions{
            .view = {.gutter = false, .highlight_current_line = false},
            .caret_blink = false,
        }));
    set_visible(false);
}

const config::SettingSpec* SettingsDialog::selected() const {
    return selected_ < items_.size() ? items_[selected_] : nullptr;
}

void SettingsDialog::open(std::string_view category) {
    const auto* const found = std::ranges::find(kCategories, category, &SettingsCategory::id);
    select_category(
        found == kCategories.end() ? 0 : static_cast<std::size_t>(found - kCategories.begin()));
    set_visible(true);
}

void SettingsDialog::close() {
    set_visible(false);
    message_.clear();
    pending_ = nullptr;
}

void SettingsDialog::dispatch_pending() {
    if (auto const action = std::exchange(pending_, nullptr)) action();
}

void SettingsDialog::select_category(std::size_t index) {
    category_ = index;
    items_.clear();
    for (const auto& spec : settings_->schema().all())
        if (spec.category == kCategories[category_].id && !spec.title.empty())
            items_.push_back(&spec);
    scroll_ = 0;
    select(0);
}

void SettingsDialog::select(std::size_t index) {
    selected_ = index;
    message_.clear();
    error_ = false;
    load_input();
    ensure_visible();
    layout();
    focus_value();
    ++revision_;
}

void SettingsDialog::load_input() {
    const auto* spec = selected();
    const bool editable = spec && !spec->default_value.as_bool() && spec->choices.empty();
    original_input_ = spec ? input_text(settings_->user_value(spec->key)) : std::string{};
    // У каждого значения своя история: Undo не переносит текст соседней настройки.
    remove_child(*input_);
    input_doc_ = std::make_shared<Document>(original_input_);
    input_ = add_child(std::make_unique<EditorWidget>(
        input_doc_, *measurer_, *clipboard_, *glyphs_,
        EditorOptions{
            .auto_indent = false,
            .scroll_margin_lines = 0,
            .scroll_beyond_last_line = false,
        },
        EditorWidgetOptions{
            .view = {.gutter = false, .highlight_current_line = false},
            .caret_blink = false,
        }));
    input_->set_visible(editable);
    input_->controller().set_selections(
        SelectionSet(Selection::range(0, input_doc_->text().size())));
    layout();
}

void SettingsDialog::focus_value() {
    if (host()) host()->set_focus(input_->visible() ? static_cast<Widget*>(input_) : this);
}

bool SettingsDialog::has_draft() const {
    return input_->visible() && input_doc_->text().text() != original_input_;
}

bool SettingsDialog::save(const json::Value& value) {
    const auto* spec = selected();
    if (!spec || !on_save) return false;
    const auto result = on_save(spec->key, value);
    error_ = !result;
    message_ = result ? "Saved" : result.error().message;
    if (result) {
        load_input();
        focus_value();
    }
    ++revision_;
    return result.has_value();
}

bool SettingsDialog::apply_draft() {
    const auto* spec = selected();
    if (!spec || !has_draft()) return true;
    const auto value = parse_setting_input(*spec, input_doc_->text().text());
    if (value) return save(*value);
    message_ = value.error().message;
    error_ = true;
    ++revision_;
    return false;
}

void SettingsDialog::move_selection(int direction) {
    if (items_.empty() || !apply_draft()) return;
    select(adjacent(selected_, items_.size(), direction));
}

void SettingsDialog::move_category(int direction) {
    if (!apply_draft()) return;
    select_category(adjacent(category_, kCategories.size(), direction));
}

void SettingsDialog::accept() {
    const auto* spec = selected();
    if (!spec) return;
    const auto& value = settings_->user_value(spec->key);
    if (const auto boolean = value.as_bool()) {
        (void)save(!*boolean);
    } else if (!spec->choices.empty()) {
        const auto found = std::ranges::find(spec->choices, input_text(value));
        const auto index = found == spec->choices.end()
                               ? 0
                               : (static_cast<std::size_t>(found - spec->choices.begin()) + 1) %
                                     spec->choices.size();
        (void)save(spec->choices[index]);
    } else {
        (void)apply_draft();
    }
}

void SettingsDialog::use_default() {
    if (const auto* spec = selected()) (void)save(spec->default_value);
}

void SettingsDialog::refresh() {
    if (!visible()) return;
    if (host() && (!host()->focus() || !host()->focus()->is_within(*this) ||
                   (input_->visible() && host()->focus() == this))) focus_value();
    const auto* spec = selected();
    if (!visible() || !spec || has_draft() ||
        input_text(settings_->user_value(spec->key)) == original_input_)
        return;
    load_input();
    focus_value();
    ++revision_;
}

float SettingsDialog::row_height() const {
    return std::round(measurer_->line_height() * 2.1F);
}

render::Rect SettingsDialog::list_rect() const {
    const auto& b = bounds();
    const auto pad = measurer_->cell_width();
    const float side = std::min(pad * 23, b.w * 0.3F);
    const float reserved_rows = b.h < row_height() * 12 ? 4.0F : 6.0F;
    return {
        b.x + side + pad,
        b.y + (row_height() * 2),
        std::max(0.0F, b.w - side - pad * 3),
        std::max(0.0F, b.h - (row_height() * reserved_rows)),
    };
}

render::Rect SettingsDialog::row_rect(std::size_t index) const {
    const auto list = list_rect();
    return {
        list.x,
        list.y + (row_height() * (static_cast<float>(index) - static_cast<float>(scroll_))),
        list.w,
        row_height(),
    };
}

render::Rect SettingsDialog::category_rect(std::size_t index) const {
    const auto& b = bounds();
    const float pad = measurer_->cell_width();
    const float height =
        std::min(row_height(), list_rect().h / static_cast<float>(kCategories.size()));
    return {
        b.x + pad,
        list_rect().y + (height * static_cast<float>(index)),
        std::max(0.0F, list_rect().x - b.x - pad * 3),
        height,
    };
}

render::Rect SettingsDialog::button_rect(int index) const {
    const auto& b = bounds();
    const float pad = measurer_->cell_width();
    const float width = std::min(pad * 17, std::max(0.0F, (b.w - (pad * 4)) / 3));
    return {
        b.right() - pad - (width * static_cast<float>(3 - index)),
        b.bottom() - (row_height() * 1.2F),
        width - pad,
        row_height() * 0.8F,
    };
}

void SettingsDialog::ensure_visible() {
    const auto count =
        std::max<std::size_t>(1, static_cast<std::size_t>(list_rect().h / row_height()));
    scroll_ = std::min(selected_, scroll_);
    if (selected_ >= scroll_ + count) scroll_ = selected_ - count + 1;
}

void SettingsDialog::place(const render::Rect& window) {
    const float pad = measurer_->cell_width();
    const float width = std::min(window.w, pad * 112);
    const float height = std::min(window.h, row_height() * 17);
    set_bounds(
        {window.x + ((window.w - width) / 2), window.y + ((window.h - height) / 2), width, height});
    ensure_visible();
    layout();
}

void SettingsDialog::layout() {
    if (!input_->visible()) return;
    const auto r = row_rect(selected_);
    input_->set_bounds({
        r.x + (r.w * 0.55F),
        r.y + ((r.h - measurer_->line_height()) / 2),
        std::max(0.0F, r.w * 0.45F - measurer_->cell_width()),
        measurer_->line_height(),
    });
}

void SettingsDialog::draw_text(PaintContext& context, std::string_view text,
                               const render::Rect& rect, render::Color color) const {
    const auto& font = measurer_->font();
    context.glyphs.draw_text(
        font, fit_text(*measurer_, std::string(text), rect.w), rect.x,
        rect.y + ((rect.h - measurer_->line_height()) / 2) + font.metrics().ascent, color);
}

void SettingsDialog::paint_rows(PaintContext& context) {
    const auto list = list_rect();
    context.renderer.push_clip(list);
    for (std::size_t i = scroll_; i < items_.size(); ++i) {
        auto const r = row_rect(i);
        if (r.bottom() > list.bottom()) break;
        if (i == selected_) context.renderer.fill_rect(r, context.theme.list_selected);
        const float pad = measurer_->cell_width();
        draw_text(context, items_[i]->title, {r.x + pad, r.y, (r.w * 0.52F) - pad, r.h},
                  context.theme.text);
        const auto& value = settings_->user_value(items_[i]->key);
        if (i != selected_ || !input_->visible()) {
            const auto boolean = value.as_bool();
            std::string text = input_text(value);
            if (boolean)
                text = *boolean ? "[x] Enabled" : "[ ] Disabled";
            else if (!items_[i]->choices.empty())
                text += "  >";
            draw_text(context, text, {r.x + (r.w * 0.55F), r.y, (r.w * 0.45F) - pad, r.h},
                      context.theme.text);
        }
    }
    if (input_->visible()) {
        auto theme = context.theme;
        theme.background = theme.panel_input_background;
        input_->view().set_theme(theme);
        context.renderer.fill_rect(input_->bounds(), theme.background);
        paint_children(context);
    }
    context.renderer.pop_clip();
}

void SettingsDialog::paint_details(PaintContext& context) {
    const auto& b = bounds();
    const float pad = measurer_->cell_width();
    const float line = measurer_->line_height();
    if (const auto* spec = selected(); spec && b.h >= row_height() * 12) {
        std::string_view description = spec->description;
        float y = b.bottom() - (row_height() * 3.8F);
        while (!description.empty() && y < b.bottom() - (row_height() * 1.8F)) {
            const auto end = description.find('\n');
            draw_text(context, description.substr(0, end),
                      {b.x + (pad * 2), y, b.w - (pad * 4), line}, context.theme.status_text);
            description =
                end == std::string_view::npos ? std::string_view{} : description.substr(end + 1);
            y += line;
        }
    }
    const auto color = error_ ? context.theme.status_error : context.theme.status_text;
    draw_text(context,
              message_.empty()
                  ? "Tab: next setting   Ctrl+Tab: category   Enter: apply   Esc: close"
                  : message_,
              {b.x + (pad * 2), b.bottom() - (row_height() * 1.9F), b.w - (pad * 4), line}, color);
    std::string_view action = "Apply";
    if (const auto* spec = selected()) {
        if (spec->default_value.as_bool())
            action = "Toggle";
        else if (!spec->choices.empty())
            action = "Next Value";
    }
    const std::string_view labels[] = {action, "Use Default", "Close"};
    for (int i = 0; i < 3; ++i) {
        auto rect = button_rect(i);
        context.renderer.fill_rect(rect, context.theme.panel_input_background);
        rect.x += pad;
        rect.w = std::max(0.0F, rect.w - (pad * 2));
        draw_text(context, labels[i], rect, context.theme.text);
    }
}

void SettingsDialog::paint(PaintContext& context) {
    const auto& b = bounds();
    const float pad = measurer_->cell_width();
    context.renderer.push_clip(b);
    context.renderer.fill_rect(b, context.theme.panel_border);
    context.renderer.fill_rect({b.x + 1, b.y + 1, std::max(0.0F, b.w - 2), std::max(0.0F, b.h - 2)},
                               context.theme.panel_background);
    draw_text(context, "Settings", {b.x + (pad * 2), b.y, b.w - (pad * 4), row_height()},
              context.theme.tab_active_text);
    draw_text(context, "User preferences; project and language overrides still apply.",
              {b.x + (pad * 2), b.y + row_height(), b.w - (pad * 4), row_height() * 0.7F},
              context.theme.status_text);
    for (std::size_t i = 0; i < kCategories.size(); ++i) {
        auto rect = category_rect(i);
        if (i == category_) context.renderer.fill_rect(rect, context.theme.list_selected);
        rect.x += pad;
        rect.w = std::max(0.0F, rect.w - (pad * 2));
        draw_text(context, kCategories[i].title, rect, context.theme.text);
    }
    paint_rows(context);
    paint_details(context);
    context.renderer.pop_clip();
}

bool SettingsDialog::on_mouse_down(const platform::MouseButtonEvent& event) {
    if (event.button != platform::MouseButton::Left) return true;
    const auto inside = [&](const render::Rect& r) {
        return event.x >= r.x && event.x < r.right() && event.y >= r.y && event.y < r.bottom();
    };
    for (std::size_t i = 0; i < kCategories.size(); ++i)
        if (inside(category_rect(i))) {
            pending_ = [this, i] {
                if (apply_draft()) select_category(i);
            };
            return true;
        }
    for (int i = 0; i < 3; ++i)
        if (inside(button_rect(i))) {
            pending_ = [this, i] {
                if (i == 0) accept();
                if (i == 1) use_default();
                if (i == 2 && on_close) on_close();
            };
            return true;
        }
    const auto list = list_rect();
    if (inside(list)) {
        const auto index = scroll_ + static_cast<std::size_t>((event.y - list.y) / row_height());
        if (index < items_.size())
            pending_ = [this, index] {
                if (!apply_draft()) return;
                select(index);
                if (!input_->visible()) accept();
            };
    }
    return true;
}

bool SettingsDialog::on_wheel(const platform::WheelEvent& event) {
    if (event.dy != 0)
        pending_ = [this, direction = event.dy > 0 ? -1 : 1] { move_selection(direction); };
    return true;
}

bool SettingsDialog::on_text(std::string_view text) {
    if (text == " ") accept();
    return true;
}

}  // namespace b3ed::ui
