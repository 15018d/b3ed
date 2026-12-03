// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/quick_panel.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/utf8.hpp"
#include "core/case_fold.hpp"
#include "ui/status_bar.hpp"

namespace b3ed::ui {
namespace {

constexpr std::size_t kMaxVisibleRows = 12;

}  // namespace

DropdownPlacement dropdown_placement(const render::Rect& anchor, const render::Rect& viewport,
                                     float row_height, float header_height, std::size_t rows,
                                     float minimum_width) {
    row_height = std::max(1.0F, row_height);
    const float below = std::max(0.0F, viewport.bottom() - anchor.bottom());
    const float above = std::max(0.0F, anchor.y - viewport.y);
    float available = std::max(below, above);
    if (available < header_height + row_height) available = std::max(0.0F, viewport.h);
    const auto capacity = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::max(0.0F, available - header_height) / row_height));
    const auto count = std::min({std::max<std::size_t>(1, rows), kMaxVisibleRows, capacity});
    const float height = std::min(std::max(0.0F, viewport.h),
                                  header_height + (row_height * static_cast<float>(count)));
    const float width = std::min(std::max(0.0F, viewport.w), std::max(anchor.w, minimum_width));
    const float x =
        std::clamp(anchor.x, viewport.x, std::max(viewport.x, viewport.right() - width));
    float y = anchor.bottom();
    if (below < height && above > below) y = anchor.y - height;
    y = std::clamp(y, viewport.y, std::max(viewport.y, viewport.bottom() - height));
    return {{x, y, width, height}, count};
}

void bounded_fuzzy_filter(std::vector<QuickItem>& items, std::string_view query) {
    if (query.size() > 512 || !utf8::is_valid(query)) { items.clear(); return; }
    std::size_t work = 0;
    constexpr std::size_t limit = std::size_t{256} * 1024;
    for (const auto& item : items) {
        if (item.label.size() > (limit - work) / std::max(std::size_t{1}, query.size())) { work = limit + 1; break; }
        work += query.size() * item.label.size();
    }
    if (work <= limit) { fuzzy_filter(items, query); return; }
    std::erase_if(items, [&](auto& item) {
        item.match = {};
        std::size_t wanted = 0;
        for (std::size_t index = 0; index < item.label.size() && wanted < query.size();) {
            const auto candidate = utf8::decode(item.label, index);
            const auto next = utf8::decode(query, wanted);
            if (simple_fold(candidate.cp) == simple_fold(next.cp)) wanted += next.len;
            index += candidate.len;
        }
        return wanted != query.size();
    });
}
void fuzzy_filter(std::vector<QuickItem>& items, std::string_view query) {
    if (query.empty()) {
        for (QuickItem& it : items) it.match = {};
        return;
    }
    std::erase_if(items, [&](QuickItem& it) {
        auto m = fuzzy_match(query, it.label);
        if (!m) return true;
        it.match = std::move(*m);
        return false;
    });
    std::ranges::stable_sort(items, [](const QuickItem& a, const QuickItem& b) { return a.match.score > b.match.score; });
}

QuickPanel::QuickPanel(FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard)
    : measurer_(&measurer), input_doc_(std::make_shared<Document>()) {
    const EditorOptions input_options{.auto_indent = false, .scroll_margin_lines = 0, .scroll_beyond_last_line = false};
    input_ = add_child(std::make_unique<EditorWidget>(
        input_doc_, measurer, clipboard, glyphs, input_options,
        EditorWidgetOptions{.view = {.gutter = false, .highlight_current_line = false}}));
    input_changed_ = input_doc_->on_change().connect([this](const DocumentChange&) {
        if (open_ && !suppress_refilter_) refilter();
    });
    set_visible(false);
}

std::string QuickPanel::query() const {
    // Вставленные переводы строк — пробелы: запрос всегда однострочный.
    std::string q = input_doc_->text().text();
    std::ranges::replace(q, '\n', ' ');
    return q;
}

void QuickPanel::set_query(std::string_view text) {
    suppress_refilter_ = true;
    if (!input_doc_->text().empty()) (void)input_doc_->erase(0, input_doc_->text().size());
    if (!text.empty()) (void)input_doc_->insert(0, text);
    suppress_refilter_ = false;
    input_->controller().set_selections(SelectionSet(Selection::caret(input_doc_->text().size())));
    refilter();
}

void QuickPanel::open(QuickPanelSpec spec) {
    dropdown_.reset();
    row_limit_ = kMaxVisibleRows;
    spec_ = std::move(spec);
    input_->set_visible(true);
    open_ = true;
    message_.clear();
    set_query(spec_.initial_text);
    set_visible(true);
}

void QuickPanel::close() {
    open_ = false;
    set_visible(false);
    spec_ = {};  // колбэки могут держать ресурсы владельца
    items_.clear();
}

void QuickPanel::poll() {
    if (open_ && spec_.poll && spec_.poll()) refresh();
}

void QuickPanel::refresh() {
    if (!open_) return;
    // Порядок может измениться при фоновом обновлении. Позиционные id владельцев
    // иногда переиспользуются: сохраняем выбор только при прежнем содержимом пункта.
    std::optional<QuickItem> chosen;
    if (selected_ < items_.size() && !items_[selected_].id.empty()) chosen = items_[selected_];
    const auto previous_scroll = scroll_;
    refilter();
    if (!chosen) return;
    const auto& previous = *chosen;
    const auto found = std::ranges::find_if(items_, [&](const QuickItem& item) {
        return item.id == previous.id && item.label == previous.label &&
               item.detail == previous.detail && item.hint == previous.hint;
    });
    if (found == items_.end()) return;
    selected_ = static_cast<std::size_t>(found - items_.begin());
    scroll_ = std::min(previous_scroll, items_.size() - visible_rows());
    ensure_selected_visible();
}

void QuickPanel::set_empty_text(std::string text) {
    spec_.empty_text = std::move(text);
    ++revision_;
}

void QuickPanel::set_message(std::string text, bool error) {
    message_ = std::move(text);
    message_error_ = error;
    ++revision_;
    layout();
}

void QuickPanel::refilter() {
    items_ = spec_.items ? spec_.items(query()) : std::vector<QuickItem>{};
    if (spec_.empty_message) spec_.empty_text = spec_.empty_message();
    selected_ = 0;
    scroll_ = 0;
    ++revision_;
    layout();  // высота зависит от числа строк
}

float QuickPanel::row_height() const { return std::round(measurer_->line_height() * 1.4F); }

std::size_t QuickPanel::visible_rows() const {
    return std::min(items_.size(), row_limit_);
}

float QuickPanel::list_top() const {
    const float pad = std::round(measurer_->cell_width() * 0.5F);
    float top = input_->bounds().bottom() + pad;
    if (!message_.empty()) top += row_height();
    return top;
}

void QuickPanel::place(const render::Rect& window) {
    dropdown_.reset();
    row_limit_ = kMaxVisibleRows;
    const float cell = measurer_->cell_width();
    const float width = std::min(window.w - (cell * 4), cell * 90);
    const float input_h = std::round(measurer_->line_height() * 1.6F);
    const float message_h = message_.empty() ? 0 : row_height();
    const float list_h = static_cast<float>(std::max<std::size_t>(visible_rows(), 1)) * row_height();
    set_bounds({std::round(window.x + ((window.w - width) / 2)), std::round(window.y + (measurer_->line_height() * 0.6F)),
                width, input_h + message_h + list_h + cell});
}

void QuickPanel::place_dropdown(const render::Rect& anchor, const render::Rect& viewport) {
    dropdown_ = DropdownAnchor{
        anchor,
        viewport,
    };
    layout();
}

void QuickPanel::select_item(std::string_view id) {
    const auto found = std::ranges::find(items_, id, &QuickItem::id);
    if (found == items_.end()) return;
    selected_ = static_cast<std::size_t>(found - items_.begin());
    ensure_selected_visible();
    ++revision_;
}

void QuickPanel::layout() {
    if (open_ && dropdown_) {
        const float header = std::round(measurer_->line_height() * 1.6F) + measurer_->cell_width();
        const auto placed = dropdown_placement(dropdown_->field, dropdown_->viewport, row_height(),
                                               header, items_.size(), measurer_->cell_width() * 32);
        row_limit_ = placed.rows;
        const auto& old = bounds();
        const auto& next = placed.bounds;
        if (std::abs(old.x - next.x) > 0.5F || std::abs(old.y - next.y) > 0.5F ||
            std::abs(old.w - next.w) > 0.5F || std::abs(old.h - next.h) > 0.5F) {
            Widget::set_bounds(next);
            return;
        }
        ensure_selected_visible();
    }
    const render::Rect& b = bounds();
    const float pad = std::round(measurer_->cell_width() * 0.5F);
    const float input_h = std::round(measurer_->line_height() * 1.6F);
    const float lh = measurer_->line_height();
    input_->set_bounds({b.x + pad, b.y + pad + std::round((input_h - lh) / 2), b.w - (pad * 2), lh});
    // Высота под число строк: «место» берём из текущего положения панели.
    if (open_ && b.w > 0 && !dropdown_) {
        const float message_h = message_.empty() ? 0 : row_height();
        const float h = input_h + message_h + (static_cast<float>(std::max<std::size_t>(visible_rows(), 1)) * row_height()) +
                        measurer_->cell_width();
        if (std::abs(h - b.h) > 0.5F) {
            Widget::set_bounds({b.x, b.y, b.w, h});  // повторный layout() — уже с той же высотой
        }
    }
}

void QuickPanel::move_selection(int delta) {
    if (items_.empty()) return;
    const auto n = static_cast<long long>(items_.size());
    selected_ = static_cast<std::size_t>((((static_cast<long long>(selected_) + delta) % n) + n) % n);  // по кругу
    ensure_selected_visible();
    ++revision_;
}

void QuickPanel::move_page(int direction) {
    if (items_.empty()) return;
    const auto page = static_cast<long long>(std::max<std::size_t>(1, visible_rows() - 1));
    selected_ = static_cast<std::size_t>(std::clamp(static_cast<long long>(selected_) + (direction * page), 0LL,
                                                    static_cast<long long>(items_.size()) - 1));
    ensure_selected_visible();
    ++revision_;
}

void QuickPanel::ensure_selected_visible() {
    const std::size_t rows = visible_rows();
    if (rows == 0) {
        scroll_ = 0;
        return;
    }
    scroll_ = std::min(scroll_, selected_);
    if (selected_ >= scroll_ + rows) scroll_ = selected_ + 1 - rows;
}

QuickAccept QuickPanel::accept() {
    if (!open_ || !spec_.on_accept) return QuickAccept::kClose;
    const std::string q = query();
    // Копия: on_accept может переоткрыть панель (новые колбэки) или перезапросить список.
    const auto handler = spec_.on_accept;
    if (items_.empty()) return handler(nullptr, q);
    const QuickItem chosen = items_[selected_];
    return handler(&chosen, q);
}

bool QuickPanel::complete() {
    if (!open_ || !spec_.on_complete || items_.empty()) return false;
    auto text = spec_.on_complete(items_[selected_], query());
    if (!text) return false;
    set_query(*text);
    return true;
}

bool QuickPanel::on_mouse_down(const platform::MouseButtonEvent& e) {
    const float top = list_top();
    if (e.y < top) return false;
    const auto row = static_cast<std::size_t>((e.y - top) / row_height());
    if (row >= visible_rows() || scroll_ + row >= items_.size()) return true;
    selected_ = scroll_ + row;
    ++revision_;
    if (e.button == platform::MouseButton::Left && on_mouse_accept) on_mouse_accept();
    return true;
}

bool QuickPanel::on_wheel(const platform::WheelEvent& e) {
    if (items_.size() <= visible_rows()) return true;
    scroll_ = static_cast<std::size_t>(std::clamp(static_cast<long long>(scroll_) - static_cast<long long>(std::lround(e.dy * 3)),
                                                  0LL, static_cast<long long>(items_.size() - visible_rows())));
    ++revision_;
    return true;
}

void QuickPanel::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float pad = std::round(m.cell_width * 0.5F);
    const float border = std::max(1.0F, std::round(m.cell_width * 0.1F));
    const float rh = row_height();
    const float baseline_in_row = std::round(((rh - (m.ascent + m.descent)) / 2) + m.ascent);

    ctx.renderer.push_clip(b);
    ctx.renderer.fill_rect(b, th.panel_border);
    ctx.renderer.fill_rect({b.x + border, b.y + border, b.w - (border * 2), b.h - (border * 2)}, th.panel_background);
    const render::Rect& in = input_->bounds();
    const float text_x = b.x + (pad * 2);
    if (input_->visible()) {
        ctx.renderer.fill_rect({in.x - pad, in.y - pad, in.w + (pad * 2), in.h + (pad * 2)},
                               th.panel_input_background);
        EditorTheme input_theme = th;
        input_theme.background = th.panel_input_background;
        input_->view().set_theme(input_theme);
        paint_children(ctx);
    }
    if (input_doc_->text().empty() && !spec_.placeholder.empty()) {
        const auto title = fit_text(*measurer_, spec_.placeholder, b.w - (pad * 4));
        measurer_->draw_text(ctx.glyphs, title, text_x, in.y + m.ascent,
                             input_->visible() ? th.dim_text : th.text);
    }

    if (!message_.empty()) {
        const float top = in.bottom() + pad;
        measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, message_, b.w - (pad * 4)), text_x, top + baseline_in_row,
                             message_error_ ? th.status_error : th.dim_text);
    }
    const float top0 = list_top();
    if (items_.empty()) measurer_->draw_text(ctx.glyphs, spec_.empty_text, text_x, top0 + baseline_in_row, th.dim_text);
    for (std::size_t row = 0; row < visible_rows(); ++row) {
        const std::size_t i = scroll_ + row;
        if (i >= items_.size()) break;
        const QuickItem& it = items_[i];
        const float top = top0 + (static_cast<float>(row) * rh);
        const float baseline = top + baseline_in_row;
        if (i == selected_) ctx.renderer.fill_rect({b.x + border, top, b.w - (border * 2), rh}, th.list_selected);

        const auto secondary = i == selected_ ? th.text : th.dim_text;
        const float hint_w = it.hint.empty() ? 0 : measurer_->layout(it.hint).width;
        const float label_avail = b.w - (pad * 6) - hint_w;
        const std::string label = fit_text(*measurer_, it.label, label_avail);
        measurer_->draw_text(ctx.glyphs, label, text_x, baseline, it.disabled ? secondary : th.text);
        // Совпавшие символы — поверх, цветом подсветки (в пределах показанной части).
        if (!it.disabled && !it.match.positions.empty()) {
            const LineLayout& layout = measurer_->layout(it.label);
            for (const std::size_t pos : it.match.positions) {
                if (pos >= label.size() || label.compare(0, pos + 1, it.label, 0, pos + 1) != 0) continue;
                const std::size_t len = utf8::decode(it.label, pos).len;
                measurer_->draw_text(ctx.glyphs, it.label.substr(pos, len), text_x + layout.x_of(pos), baseline, th.list_match);
            }
        }
        if (!it.detail.empty()) {
            const float label_w = measurer_->layout(label).width;
            const float detail_avail = label_avail - label_w - m.cell_width;
            if (detail_avail > m.cell_width * 3)
                measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, it.detail, detail_avail), text_x + label_w + m.cell_width,
                                     baseline, secondary);
        }
        if (!it.hint.empty()) measurer_->draw_text(ctx.glyphs, it.hint, b.right() - hint_w - (pad * 2), baseline, secondary);
    }
    if (dropdown_ && items_.size() > visible_rows()) {
        const float height = static_cast<float>(visible_rows()) * rh;
        const float thumb =
            height * static_cast<float>(visible_rows()) / static_cast<float>(items_.size());
        const float offset =
            height * static_cast<float>(scroll_) / static_cast<float>(items_.size());
        ctx.renderer.fill_rect({b.right() - (border * 3), top0 + offset, border * 2, thumb},
                               th.dim_text);
    }
    ctx.renderer.pop_clip();
}

}  // namespace b3ed::ui
