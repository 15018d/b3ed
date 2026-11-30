// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/info_popup.hpp"

#include <algorithm>
#include <cmath>

#include "core/utf8.hpp"

namespace b3ed::ui {

float InfoPopup::row_height() const {
    return std::round(measurer_->line_height() * 1.15F);
}

void InfoPopup::set_text(std::string_view text) {
    text_ = std::string(text);
    scroll_ = 0;
    highlight_start_ = highlight_end_ = 0;
    wrap(measurer_->cell_width() * kMaxWidthCells);
    request_redraw();
}

void InfoPopup::set_highlight(std::size_t start, std::size_t end) {
    highlight_start_ = start;
    highlight_end_ = end;
    request_redraw();
}

// Перенос по словам (слово длиннее строки — по символам).
void InfoPopup::wrap(float max_width) {
    lines_.clear();
    std::string_view rest = text_;
    while (!rest.empty() || lines_.empty()) {
        const std::size_t nl = rest.find('\n');
        std::string_view para = rest.substr(0, nl);
        rest = nl == std::string_view::npos ? std::string_view() : rest.substr(nl + 1);
        std::string line;
        while (!para.empty()) {
            const std::size_t sp = para.find(' ');
            const std::string_view word =
                para.substr(0, sp == std::string_view::npos ? para.size() : sp + 1);
            std::string candidate = line + std::string(word);
            if (!line.empty() && measurer_->layout(candidate).width > max_width) {
                while (!line.empty() && line.back() == ' ') line.pop_back();
                lines_.push_back(std::move(line));
                line.clear();
                candidate = std::string(word);
            }
            // Слово само длиннее строки — режем по кодовым точкам.
            while (measurer_->layout(candidate).width > max_width && utf8::length(candidate) > 1) {
                std::size_t cut = 0;
                std::size_t taken = 0;
                while (cut < candidate.size()) {
                    const std::size_t next = cut + utf8::decode(candidate, cut).len;
                    if (measurer_->layout(std::string_view(candidate).substr(0, next)).width >
                            max_width &&
                        taken > 0)
                        break;
                    cut = next;
                    ++taken;
                }
                lines_.push_back(candidate.substr(0, cut));
                candidate.erase(0, cut);
            }
            line = std::move(candidate);
            para.remove_prefix(word.size());
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        lines_.push_back(std::move(line));
        if (nl == std::string_view::npos) break;
    }
    while (lines_.size() > 1 && lines_.back().empty()) lines_.pop_back();
    line_offsets_.clear();
    std::size_t offset = 0;
    for (const std::string& line : lines_) {
        const std::size_t found = text_.find(line, offset);
        line_offsets_.push_back(found == std::string::npos ? offset : found);
        offset = line_offsets_.back() + line.size();
    }
}

void InfoPopup::place(const render::Rect& anchor, const render::Rect& window, bool above) {
    const float cell = measurer_->cell_width();
    const float pad = std::round(cell * 0.8F);
    float text_w = 0;
    for (const std::string& l : lines_) text_w = std::max(text_w, measurer_->layout(l).width);
    const float w = std::min(text_w + (pad * 2), window.w);
    const std::size_t visible = std::min(lines_.size(), kMaxVisibleLines);
    const float h = (static_cast<float>(visible) * row_height()) + (pad * 2);
    const float x = std::clamp(anchor.x, window.x, std::max(window.x, window.right() - w));
    float y = anchor.bottom() + 2;
    const bool fits_above = anchor.y - h - 2 >= window.y;
    if ((above && fits_above) || (y + h > window.bottom() && fits_above)) y = anchor.y - h - 2;
    y = std::max(window.y, std::min(y, window.bottom() - h));
    set_bounds({std::round(x), std::round(y), std::round(w), std::round(h)});
}

bool InfoPopup::on_wheel(const platform::WheelEvent& e) {
    if (lines_.size() <= kMaxVisibleLines) return true;
    const auto max_scroll = static_cast<long long>(lines_.size() - kMaxVisibleLines);
    const long long next =
        static_cast<long long>(scroll_) - static_cast<long long>(std::lround(e.dy * 3));
    scroll_ = static_cast<std::size_t>(std::clamp(next, 0LL, max_scroll));
    request_redraw();
    return true;
}

void InfoPopup::paint(PaintContext& ctx) {
    const render::Rect& b = bounds();
    const EditorTheme& th = ctx.theme;
    const render::Font& font = measurer_->font();
    const render::FontMetrics& m = font.metrics();
    const float pad = std::round(m.cell_width * 0.8F);
    const float border = std::max(1.0F, std::round(m.cell_width * 0.1F));
    const float rh = row_height();
    ctx.renderer.fill_rect(b, th.panel_border);
    ctx.renderer.fill_rect({b.x + border, b.y + border, b.w - (border * 2), b.h - (border * 2)},
                           th.panel_background);
    ctx.renderer.push_clip(b);
    const float baseline_in_row = std::round(((rh - (m.ascent + m.descent)) / 2) + m.ascent);
    const std::size_t last = std::min(lines_.size(), scroll_ + kMaxVisibleLines);
    for (std::size_t i = scroll_; i < last; ++i) {
        const float top = b.y + pad + (static_cast<float>(i - scroll_) * rh);
        measurer_->draw_text(ctx.glyphs, lines_[i], b.x + pad, top + baseline_in_row, th.text);
        // Диапазон задан в исходном тексте: подсветка сохраняется и после переноса.
        const std::size_t offset = line_offsets_[i];
        const std::size_t start = std::max(offset, highlight_start_);
        const std::size_t end = std::min(offset + lines_[i].size(), highlight_end_);
        if (end > start) {
            const LineLayout& layout = measurer_->layout(lines_[i]);
            const std::string part = lines_[i].substr(start - offset, end - start);
            const float x = b.x + pad + layout.x_of(start - offset);
            measurer_->draw_text(ctx.glyphs, part, x, top + baseline_in_row, th.list_match);
            ctx.renderer.fill_rect(
                {x, top + rh - 2, layout.x_of(end - offset) - layout.x_of(start - offset), 1},
                th.list_match);
        }
    }
    ctx.renderer.pop_clip();
}

}  // namespace b3ed::ui
