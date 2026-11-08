// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/command_palette.hpp"

#include <algorithm>
#include <cmath>

#include "core/utf8.hpp"
#include "ui/status_bar.hpp"

namespace b3ed::ui {
namespace {

constexpr std::size_t kMaxVisibleRows = 12;

bool is_internal(std::string_view name) {
    return name.starts_with("palette.") || name == "app.command_palette";
}

}  // namespace

CommandPalette::CommandPalette(commands::CommandRegistry& registry, const Keymap& keymap, FontMeasurer& measurer,
                               render::GlyphCache& glyphs, Clipboard& clipboard)
    : registry_(&registry), keymap_(&keymap), measurer_(&measurer),
      input_doc_(std::make_shared<Document>()) {
    const EditorOptions input_options{.auto_indent = false, .scroll_margin_lines = 0, .scroll_beyond_last_line = false};
    input_ = add_child(std::make_unique<EditorWidget>(
        input_doc_, measurer, clipboard, glyphs, input_options,
        EditorWidgetOptions{.view = {.gutter = false, .highlight_current_line = false}}));
    input_changed_ = input_doc_->on_change().connect([this](const DocumentChange&) { refilter(); });
    set_visible(false);
}

void CommandPalette::open() {
    // Очистить поле ввода прошлого раза.
    if (!input_doc_->text().empty()) (void)input_doc_->erase(0, input_doc_->text().size());
    input_->controller().set_selections(SelectionSet(Selection::caret(0)));
    open_ = true;
    selected_ = 0;
    scroll_ = 0;
    refilter();
    set_visible(true);
}

void CommandPalette::close() {
    open_ = false;
    set_visible(false);
}

void CommandPalette::refilter() {
    // Запрос — текст поля ввода (вставленные переводы строк считаем пробелами).
    std::string query = input_doc_->text().text();
    std::ranges::replace(query, '\n', ' ');
    items_.clear();
    for (const commands::CommandInfo* info : registry_->all()) {
        if (is_internal(info->name) || info->requires_args) continue;
        Item item{info->name, info->title.empty() ? info->name : info->title,
                  display_keys(keymap_->shortcut_for(info->name).value_or("")), {}};
        if (!query.empty()) {
            auto m = fuzzy_match(query, item.title);
            if (!m) continue;
            item.match = std::move(*m);
        }
        items_.push_back(std::move(item));
    }
    if (query.empty()) {
        // Недавние — первыми (в порядке недавности), остальные — по заголовку.
        const auto rank = [&](const Item& it) {
            const auto pos = std::ranges::find(recent_, it.name);
            return pos == recent_.end() ? recent_.size() : static_cast<std::size_t>(pos - recent_.begin());
        };
        std::ranges::stable_sort(items_, [&](const Item& a, const Item& b) {
            const std::size_t ra = rank(a);
            const std::size_t rb = rank(b);
            return ra != rb ? ra < rb : a.title < b.title;
        });
    } else {
        std::ranges::stable_sort(items_, [](const Item& a, const Item& b) {
            return a.match.score != b.match.score ? a.match.score > b.match.score : a.title < b.title;
        });
    }
    selected_ = 0;
    scroll_ = 0;
    ++revision_;
    layout();  // высота зависит от числа строк
}

float CommandPalette::row_height() const { return std::round(measurer_->line_height() * 1.4F); }

std::size_t CommandPalette::visible_rows() const { return std::min(items_.size(), kMaxVisibleRows); }

void CommandPalette::place(const render::Rect& window) {
    const float cell = measurer_->cell_width();
    const float width = std::min(window.w - (cell * 4), cell * 80);
    const float input_h = std::round(measurer_->line_height() * 1.6F);
    const float list_h = static_cast<float>(std::max<std::size_t>(visible_rows(), 1)) * row_height();
    set_bounds({std::round(window.x + ((window.w - width) / 2)), std::round(window.y + (measurer_->line_height() * 0.6F)),
                width, input_h + list_h + cell});
}

void CommandPalette::layout() {
    const render::Rect& b = bounds();
    const float pad = std::round(measurer_->cell_width() * 0.5F);
    const float input_h = std::round(measurer_->line_height() * 1.6F);
    const float lh = measurer_->line_height();
    input_->set_bounds({b.x + pad, b.y + pad + std::round((input_h - lh) / 2), b.w - (pad * 2), lh});
}

void CommandPalette::move_selection(int delta) {
    if (items_.empty()) return;
    const auto n = static_cast<long long>(items_.size());
    const long long next = ((static_cast<long long>(selected_) + delta) % n + n) % n;  // по кругу
    selected_ = static_cast<std::size_t>(next);
    ensure_selected_visible();
    ++revision_;
}

void CommandPalette::move_page(int direction) {
    if (items_.empty()) return;
    const auto page = static_cast<long long>(std::max<std::size_t>(1, visible_rows() - 1));
    const long long next = std::clamp(static_cast<long long>(selected_) + (direction * page), 0LL,
                                      static_cast<long long>(items_.size()) - 1);
    selected_ = static_cast<std::size_t>(next);
    ensure_selected_visible();
    ++revision_;
}

void CommandPalette::ensure_selected_visible() {
    const std::size_t rows = visible_rows();
    scroll_ = std::min(scroll_, selected_);
    if (selected_ >= scroll_ + rows) scroll_ = selected_ + 1 - rows;
}

void CommandPalette::remember(const std::string& name) {
    std::erase(recent_, name);
    recent_.insert(recent_.begin(), name);
    if (recent_.size() > kMaxRecent) recent_.resize(kMaxRecent);
}

std::optional<std::string> CommandPalette::accept() {
    if (items_.empty()) return std::nullopt;
    std::string name = items_[selected_].name;
    remember(name);
    close();
    return name;
}

bool CommandPalette::on_mouse_down(const platform::MouseButtonEvent& e) {
    const float list_top = input_->bounds().bottom() + std::round(measurer_->cell_width() * 0.5F);
    if (e.y < list_top) return false;
    const auto row = static_cast<std::size_t>((e.y - list_top) / row_height());
    if (scroll_ + row >= items_.size()) return true;
    selected_ = scroll_ + row;
    ++revision_;
    if (e.button == platform::MouseButton::Left) {
        if (auto name = accept(); name && on_mouse_accept) on_mouse_accept(*name);
    }
    return true;
}

bool CommandPalette::on_wheel(const platform::WheelEvent& e) {
    if (items_.size() <= visible_rows()) return true;
    const long long next = std::clamp(static_cast<long long>(scroll_) - static_cast<long long>(std::lround(e.dy * 3)), 0LL,
                                      static_cast<long long>(items_.size() - visible_rows()));
    scroll_ = static_cast<std::size_t>(next);
    ++revision_;
    return true;
}

void CommandPalette::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float pad = std::round(m.cell_width * 0.5F);
    const float border = std::max(1.0F, std::round(m.cell_width * 0.1F));

    ctx.renderer.push_clip(b);
    ctx.renderer.fill_rect(b, th.panel_border);
    ctx.renderer.fill_rect({b.x + border, b.y + border, b.w - (border * 2), b.h - (border * 2)}, th.panel_background);
    const render::Rect& in = input_->bounds();
    ctx.renderer.fill_rect({in.x - pad, in.y - pad, in.w + (pad * 2), in.h + (pad * 2)}, th.panel_input_background);
    EditorTheme input_theme = th;
    input_theme.background = th.panel_input_background;
    input_->view().set_theme(input_theme);
    paint_children(ctx);

    const float rh = row_height();
    const float list_top = in.bottom() + pad;
    const float baseline_in_row = std::round(((rh - (m.ascent + m.descent)) / 2) + m.ascent);
    if (items_.empty()) {
        ctx.glyphs.draw_text(font, "No matching commands", b.x + (pad * 2), list_top + baseline_in_row, th.dim_text);
    }
    for (std::size_t row = 0; row < visible_rows(); ++row) {
        const std::size_t i = scroll_ + row;
        if (i >= items_.size()) break;
        const Item& it = items_[i];
        const float top = list_top + (static_cast<float>(row) * rh);
        if (i == selected_) ctx.renderer.fill_rect({b.x + border, top, b.w - (border * 2), rh}, th.list_selected);

        const float shortcut_w = it.shortcut.empty() ? 0 : measurer_->layout(it.shortcut).width;
        const float text_x = b.x + (pad * 2);
        const float title_w = b.w - (pad * 6) - shortcut_w;
        const std::string title = fit_text(*measurer_, it.title, title_w);
        ctx.glyphs.draw_text(font, title, text_x, top + baseline_in_row, th.text);
        // Совпавшие символы — поверх, цветом подсветки (в пределах показанной части заголовка).
        if (!it.match.positions.empty()) {
            const LineLayout& layout = measurer_->layout(it.title);
            for (const std::size_t pos : it.match.positions) {
                if (pos >= title.size() || title.compare(0, pos + 1, it.title, 0, pos + 1) != 0) continue;
                const std::size_t len = utf8::decode(it.title, pos).len;
                ctx.glyphs.draw_text(font, it.title.substr(pos, len), text_x + layout.x_of(pos), top + baseline_in_row,
                                     th.list_match);
            }
        }
        if (!it.shortcut.empty())
            ctx.glyphs.draw_text(font, it.shortcut, b.right() - shortcut_w - (pad * 2), top + baseline_in_row, th.dim_text);
    }
    ctx.renderer.pop_clip();
}

std::optional<bool> CommandPalette::evaluate(const ContextCondition& c) const {
    if (c.key == "overlay_visible") return test_condition(c, json::Value(open_));
    if (c.key == "overlay_name") return test_condition(c, json::Value(open_ ? "command_palette" : ""));
    return std::nullopt;
}

std::vector<std::string> CommandPalette::keys() const { return {"overlay_visible", "overlay_name"}; }

}  // namespace b3ed::ui
