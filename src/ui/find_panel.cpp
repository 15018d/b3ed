// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/find_panel.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "ui/status_bar.hpp"

namespace b3ed::ui {
namespace {

constexpr std::array<std::string_view, 4> kToggleLabels{".*", "Aa", "ab", "Sel"};
constexpr std::array<std::string_view, 3> kFieldLabels{"Find:", "Replace:", "Where:"};
constexpr float kToggleCells = 3.2F;   // ширина переключателя
constexpr float kLabelCells = 10.0F;   // колонка подписей
constexpr float kStatusCells = 22.0F;  // справа — «3 of 17»

}  // namespace

FindPanel::FindPanel(FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard) : measurer_(&measurer) {
    const EditorOptions options{.auto_indent = false, .scroll_margin_lines = 0, .scroll_beyond_last_line = false};
    for (std::size_t i = 0; i < 3; ++i) {
        docs_[i] = std::make_shared<Document>();
        fields_[i] = add_child(std::make_unique<EditorWidget>(
            docs_[i], measurer, clipboard, glyphs, options,
            EditorWidgetOptions{.view = {.gutter = false, .highlight_current_line = false}}));
    }
    find_changed_ = docs_[0]->on_change().connect([this](const DocumentChange&) {
        if (!suppress_) changed();
    });
    set_visible(false);
}

void FindPanel::changed() {
    ++revision_;
    if (on_query_changed) on_query_changed();
}

float FindPanel::row_height() const { return std::round(measurer_->line_height() * 1.6F); }

std::size_t FindPanel::rows() const {
    if (mode_ == FindMode::kReplaceInFiles) return 3;
    return mode_ == FindMode::kFind ? 1 : 2;
}

bool FindPanel::compact(float width) const { return width < measurer_->cell_width() * 68; }

float FindPanel::preferred_height(float width) const {
    const auto count = rows() + (compact(width) ? 1 : 0);
    return (static_cast<float>(count) * row_height()) + std::round(measurer_->cell_width() * 1.5F);
}

bool FindPanel::toggle_visible(std::size_t i) const {
    return !(i == 0 && mode_ == FindMode::kReplaceInFiles) && !(i == 3 && project_find(mode_));
}

bool FindPanel::field_visible(Field f) const noexcept {
    switch (f) {
        case Field::kFind: return true;
        case Field::kReplace: return mode_ == FindMode::kReplace || mode_ == FindMode::kReplaceInFiles;
        case Field::kWhere: return project_find(mode_);
    }
    return false;
}

std::optional<FindPanel::Field> FindPanel::field_of(const Widget* w) const noexcept {
    for (std::size_t i = 0; i < 3; ++i)
        if (fields_[i] == w) return static_cast<Field>(i);
    return std::nullopt;
}

FindPanel::Field FindPanel::neighbour_field(Field from, int direction) const noexcept {
    for (std::size_t k = 1; k <= 3; ++k) {
        const auto i = static_cast<std::size_t>((static_cast<int>(from) + (direction * static_cast<int>(k)) + 6) % 3);
        if (field_visible(static_cast<Field>(i))) return static_cast<Field>(i);
    }
    return from;
}

void FindPanel::show(FindMode mode) {
    mode_ = mode;
    if (mode == FindMode::kReplaceInFiles) regex_ = false;
    for (std::size_t i = 0; i < 3; ++i) fields_[i]->set_visible(field_visible(static_cast<Field>(i)));
    set_visible(true);
    ++revision_;
    layout();
}

std::string FindPanel::text(Field f) const {
    return docs_[static_cast<std::size_t>(f)]->text().text();
}

void FindPanel::set_text(Field f, std::string_view text) {
    Document& d = *docs_[static_cast<std::size_t>(f)];
    suppress_ = true;
    if (!d.text().empty()) (void)d.erase(0, d.text().size());
    if (!text.empty()) (void)d.insert(0, text);
    suppress_ = false;
    field(f).controller().set_selections(SelectionSet(Selection{0, d.text().size()}));
    if (f == Field::kFind) changed();
}

FindQuery FindPanel::query() const {
    return FindQuery{.pattern = text(Field::kFind), .regex = regex_, .case_sensitive = case_sensitive_, .whole_word = whole_word_};
}
void FindPanel::set_query(const FindQuery& query) {
    regex_ = query.regex && mode_ != FindMode::kReplaceInFiles; case_sensitive_ = query.case_sensitive; whole_word_ = query.whole_word;
    set_text(Field::kFind, query.pattern);
}
void FindPanel::set_in_selection(bool enabled) {
    if (in_selection_ == enabled) return;
    in_selection_ = enabled; changed();
}

void FindPanel::toggle_regex() {
    if (mode_ == FindMode::kReplaceInFiles) return;
    regex_ = !regex_;
    changed();
}
void FindPanel::toggle_case() {
    case_sensitive_ = !case_sensitive_;
    changed();
}
void FindPanel::toggle_whole_word() {
    whole_word_ = !whole_word_;
    changed();
}

void FindPanel::set_status(std::string text, bool error) {
    if (text == status_ && error == status_error_) return;
    status_ = std::move(text);
    status_error_ = error;
    ++revision_;
}

render::Rect FindPanel::toggle_rect(std::size_t i) const {
    const float cell = measurer_->cell_width();
    const float pad = std::round(cell * 0.5F);
    const float rh = row_height();
    const float w = std::round(cell * kToggleCells);
    const float h = std::round(measurer_->line_height() * 1.2F);
    const auto& b = bounds();
    const float top = b.y + pad + (compact(b.w) ? static_cast<float>(rows()) * rh : 0);
    return {b.x + pad + (static_cast<float>(i) * (w + pad)), top + std::round((rh - h) / 2), w, h};
}

float FindPanel::label_x() const {
    const float cell = measurer_->cell_width();
    const float pad = std::round(cell * 0.5F);
    return (compact(bounds().w) ? bounds().x : toggle_rect(3).right()) + pad + cell;
}

void FindPanel::layout() {
    const render::Rect& b = bounds();
    const float cell = measurer_->cell_width();
    const float pad = std::round(cell * 0.5F);
    const float rh = row_height();
    const float lh = measurer_->line_height();
    const bool narrow = compact(b.w);
    const float input_x = narrow ? label_x() + measurer_->layout(kFieldLabels[1]).width + (pad * 3)
                                 : toggle_rect(3).right() + pad + std::round(cell * kLabelCells);
    const float input_w = std::max(0.0F, b.right() - input_x - (narrow ? pad * 2 : std::round(cell * kStatusCells)));
    std::size_t row = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        if (!field_visible(static_cast<Field>(i))) continue;
        const float top = b.y + pad + (static_cast<float>(row) * rh);
        fields_[i]->set_bounds({input_x, top + std::round((rh - lh) / 2), input_w, lh});
        ++row;
    }
}

bool FindPanel::on_mouse_down(const platform::MouseButtonEvent& e) {
    if (e.button != platform::MouseButton::Left) return false;
    for (std::size_t i = 0; i < 4; ++i) {
        if (!toggle_visible(i)) continue;
        const render::Rect r = toggle_rect(i);
        if (e.x >= r.x && e.x < r.right() && e.y >= r.y && e.y < r.bottom()) {
            if (i == 0) toggle_regex();
            if (i == 1) toggle_case();
            if (i == 2) toggle_whole_word();
            if (i == 3 && !project_find(mode_) && on_toggle_selection) on_toggle_selection();
            return true;
        }
    }
    return false;
}

void FindPanel::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float pad = std::round(m.cell_width * 0.5F);
    const float rh = row_height();
    const float border = std::max(1.0F, std::round(m.cell_width * 0.1F));
    ctx.renderer.fill_rect(b, th.panel_background);
    ctx.renderer.fill_rect({b.x, b.y, b.w, border}, th.panel_border);

    // Переключатели: включённый — подсвечен.
    const std::array<bool, 4> on{regex_, case_sensitive_, whole_word_, in_selection_};
    for (std::size_t i = 0; i < 4; ++i) {
        if (!toggle_visible(i)) continue;
        const render::Rect r = toggle_rect(i);
        ctx.renderer.fill_rect(r, on[i] ? th.list_selected : th.panel_input_background);
        const std::string label(kToggleLabels[i]);
        const float w = measurer_->layout(label).width;
        measurer_->draw_text(ctx.glyphs, label, r.x + std::round((r.w - w) / 2), r.y + std::round(((r.h - (m.ascent + m.descent)) / 2) + m.ascent),
                             on[i] ? th.tab_active_text : th.dim_text);
    }

    // Подписи и фон полей.
    for (std::size_t i = 0; i < 3; ++i) {
        if (!field_visible(static_cast<Field>(i))) continue;
        const render::Rect& in = fields_[i]->bounds();
        const float baseline = in.y + m.ascent;
        measurer_->draw_text(ctx.glyphs, std::string(kFieldLabels[i]), label_x(), baseline, th.status_text);
        ctx.renderer.fill_rect({in.x - pad, in.y - std::round((rh - in.h) / 2) + border, in.w + (pad * 2), rh - (border * 2)},
                               th.panel_input_background);
        EditorTheme input_theme = th;
        input_theme.background = th.panel_input_background;
        fields_[i]->view().set_theme(input_theme);
    }
    paint_children(ctx);

    if (!status_.empty()) {
        const render::Rect& in = fields_[0]->bounds();
        const bool narrow = compact(b.w);
        const float x = (narrow ? toggle_rect(project_find(mode_) ? 2 : 3).right() : in.right()) + (pad * 3);
        const float width = b.right() - x - pad;
        const float baseline = in.y + m.ascent + (narrow ? static_cast<float>(rows()) * rh : 0);
        if (width > pad)
            measurer_->draw_text(ctx.glyphs, fit_text(*measurer_, status_, width), x, baseline,
                                 status_error_ ? th.status_error : th.status_text);
    }
}

}  // namespace b3ed::ui
