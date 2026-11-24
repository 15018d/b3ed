// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "ui/document_view.hpp"
#include "ui/status_bar.hpp"
#include <algorithm>
#include <cmath>
namespace b3ed::ui {
DocumentView::DocumentView(const plugins::DocumentViewSpec& spec, FontMeasurer& measurer) : measurer_(&measurer) { set_document(spec, true); }
void DocumentView::set_document(const plugins::DocumentViewSpec& spec, bool reset_scroll) {
    spec_ = spec; layout_width_ = -1; ++revision_;
    if (reset_scroll) { scroll_ = 0; navigation_scroll_ = 0; }
    navigation_.clear(); std::string group;
    for (std::size_t i = 0; i < spec_.navigation.size(); ++i) {
        const auto& item = spec_.navigation[i];
        if (item.group != group) { group = item.group; navigation_.push_back({group, std::nullopt}); }
        navigation_.push_back({item.label, i});
    }
    layout();
}
void DocumentView::layout() {
    if (layout_width_ != bounds().w || layout_line_height_ != measurer_->line_height()) rebuild();
    clamp_scroll();
}
void DocumentView::rebuild() {
    layout_width_ = bounds().w; layout_line_height_ = measurer_->line_height(); rows_.clear();
    const float cell = measurer_->cell_width(); const float line = measurer_->line_height();
    navigation_width_ = navigation_.empty() ? 0 : std::min(bounds().w * 0.35F, cell * 20);
    const float width = std::max(cell, bounds().w - navigation_width_ - (cell * 4));
    float y = line * 0.7F;
    for (std::size_t index = 0; index < spec_.blocks.size(); ++index) {
        const auto& block = spec_.blocks[index];
        float scale = 1;
        if (block.kind == plugins::BlockKind::Heading) { scale = std::max(1.05F, 1.65F - (static_cast<float>(block.level) * 0.1F)); y += line * 0.4F; }
        float indent = 0;
        if (block.kind == plugins::BlockKind::Quote) indent = cell * 2;
        if (block.kind == plugins::BlockKind::List) indent = static_cast<float>(block.level - 1) * cell * 2;
        std::string text; std::vector<std::pair<std::size_t, plugins::SpanStyle>> styles;
        for (const auto& span : block.spans) { styles.emplace_back(text.size(), span.style); text += span.text; }
        std::size_t start = 0;
        while (start < text.size() || (text.empty() && start == 0)) {
            const auto newline = text.find('\n', start);
            const auto end = newline == std::string::npos ? text.size() : newline;
            const auto content = std::string_view(text).substr(start, end - start);
            const auto& shaped = measurer_->layout(content);
            const float available = std::max(cell, (width - indent) / scale);
            std::size_t row_start = 0;
            while (row_start < content.size() || (content.empty() && row_start == 0)) {
                const float origin = shaped.x_of(row_start);
                const auto first = std::ranges::upper_bound(shaped.carets, static_cast<std::uint32_t>(row_start), {}, &LineLayout::Caret::byte);
                auto stop = first;
                while (stop != shaped.carets.end() && (stop->x - origin <= available || stop == first)) ++stop;
                std::size_t row_end = stop == shaped.carets.end() ? content.size() : (stop - 1)->byte;
                // Пробел — предпочтительное место переноса; длинные слова режутся по графемам.
                if (row_end < content.size()) {
                    const auto space = content.rfind(' ', row_end);
                    if (space != std::string_view::npos && space > row_start) {
                        const auto boundary = std::ranges::lower_bound(shaped.carets, static_cast<std::uint32_t>(space + 1), {}, &LineLayout::Caret::byte);
                        if (boundary != shaped.carets.end() && boundary->byte <= row_end) row_end = boundary->byte;
                    }
                }
                if (row_end <= row_start && !content.empty()) row_end = content.size();
                Row row; row.text = std::string(content.substr(row_start, row_end - row_start)); row.block = index;
                row.y = y; row.height = line * scale * 1.15F; row.indent = indent; row.scale = scale;
                const auto absolute = start + row_start;
                plugins::SpanStyle style = plugins::SpanStyle::Normal;
                for (const auto& [at, value] : styles) {
                    if (at <= absolute) style = value;
                    else if (at < start + row_end) row.styles.emplace_back(at - absolute, value);
                }
                row.styles.insert(row.styles.begin(), {0, style});
                rows_.push_back(std::move(row)); y += line * scale * 1.15F;
                if (row_end >= content.size()) break;
                row_start = row_end;
            }
            if (newline == std::string::npos) break;
            start = end + 1;
        }
        y += line * (block.kind == plugins::BlockKind::List || block.kind == plugins::BlockKind::TableRow ? 0.15F : 0.5F);
    }
    content_height_ = y + line;
}
void DocumentView::clamp_scroll() {
    scroll_ = std::clamp(scroll_, 0.0F, std::max(0.0F, content_height_ - bounds().h));
    navigation_scroll_ = std::clamp(navigation_scroll_, 0.0F,
        std::max(0.0F, (static_cast<float>(navigation_.size()) * measurer_->line_height() * 1.4F) - bounds().h));
}
void DocumentView::paint(PaintContext& context) {
    layout(); const auto& b = bounds(); const float cell = measurer_->cell_width(); const float line = measurer_->line_height();
    context.renderer.fill_rect(b, context.theme.background);
    if (navigation_width_ > 0) {
        const render::Rect nav{b.x, b.y, navigation_width_, b.h}; context.renderer.fill_rect(nav, context.theme.panel_background);
        context.renderer.push_clip(nav);
        for (std::size_t i = 0; i < navigation_.size(); ++i) {
            const auto& item = navigation_[i]; const float y = b.y + (static_cast<float>(i) * line * 1.4F) - navigation_scroll_;
            if (y + line < b.y || y > b.bottom()) continue;
            const auto color = item.item ? context.theme.text : context.theme.tab_accent;
            context.glyphs.draw_text(measurer_->font(), fit_text(*measurer_, item.text, std::max(0.0F, navigation_width_ - (cell * 2))),
                b.x + cell, y + measurer_->font().metrics().ascent + (line * 0.2F), color);
        }
        context.renderer.pop_clip();
    }
    const render::Rect content{b.x + navigation_width_, b.y, std::max(0.0F, b.w - navigation_width_), b.h};
    context.renderer.push_clip(content);
    for (const auto& row : rows_) {
        const float y = b.y + row.y - scroll_; if (y + row.height < b.y || y > b.bottom()) continue;
        const auto& block = spec_.blocks[row.block]; const float x = content.x + (cell * 2) + row.indent;
        if (block.kind == plugins::BlockKind::Rule) {
            context.renderer.fill_rect({x, y + (line / 2), std::max(0.0F, content.right() - cell - x), 1}, context.theme.panel_border); continue;
        }
        if (block.kind == plugins::BlockKind::Code || block.kind == plugins::BlockKind::TableRow)
            context.renderer.fill_rect({content.x + cell, y, std::max(0.0F, content.w - (cell * 2)), row.height}, context.theme.current_line);
        if (block.kind == plugins::BlockKind::Quote)
            context.renderer.fill_rect({content.x + cell, y, 2, row.height}, context.theme.tab_accent);
        const auto& shaped = measurer_->layout(row.text); const float baseline = y + (measurer_->font().metrics().ascent * row.scale);
        for (const auto& glyph : shaped.glyphs) {
            auto style = plugins::SpanStyle::Normal;
            for (const auto& [at, value] : row.styles) { if (at > glyph.byte) break; style = value; }
            auto color = context.theme.text;
            if (style == plugins::SpanStyle::Link || style == plugins::SpanStyle::Emphasis) color = context.theme.tab_accent;
            if (style == plugins::SpanStyle::Code) color = context.theme.icon_folder;
            const auto& font = measurer_->fonts().font(glyph.font);
            const auto& entry = context.glyphs.get(font, glyph.id, 0);
            if (entry.rect.w <= 0) continue;
            const render::Rect dest{x + ((glyph.x + static_cast<float>(entry.left)) * row.scale),
                baseline - ((glyph.y_offset + static_cast<float>(entry.top)) * row.scale),
                static_cast<float>(entry.rect.w) * row.scale, static_cast<float>(entry.rect.h) * row.scale,};
            context.renderer.draw_mask(dest, entry.rect, color);
            if (style == plugins::SpanStyle::Strong || block.kind == plugins::BlockKind::Heading)
                context.renderer.draw_mask({dest.x + 0.6F, dest.y, dest.w, dest.h}, entry.rect, color);
            if (style == plugins::SpanStyle::Strike)
                context.renderer.fill_rect({x + (glyph.x * row.scale), baseline - (line * 0.3F), cell * row.scale, 1}, color);
        }
    }
    context.renderer.pop_clip();
    if (content_height_ > b.h && b.h > 0) {
        const float height = std::max(12.0F, b.h * b.h / content_height_);
        const float top = b.y + (scroll_ / std::max(1.0F, content_height_ - b.h) * std::max(0.0F, b.h - height));
        context.renderer.fill_rect({b.right() - 3, top, 3, height}, context.theme.panel_border);
    }
}
bool DocumentView::on_mouse_down(const platform::MouseButtonEvent& event) {
    if (event.button != platform::MouseButton::Left || !on_navigate) return false;
    if (event.x < bounds().x + navigation_width_) {
        const auto index = static_cast<std::size_t>(std::max(0.0F, event.y - bounds().y + navigation_scroll_) / (measurer_->line_height() * 1.4F));
        const auto item = index < navigation_.size() ? navigation_[index].item : std::nullopt;
        if (item) {
            const auto& source = spec_.navigation[*item].source;
            for (const auto& row : rows_) {
                const auto range = spec_.blocks[row.block].source;
                if (range && range->start <= source.start && source.start <= range->finish) { scroll_ = row.y; clamp_scroll(); ++revision_; break; }
            }
            on_navigate(source); request_redraw();
        }
    } else {
        const float y = event.y - bounds().y + scroll_;
        for (const auto& row : rows_) if (y >= row.y && y < row.y + row.height) {
            const auto source = spec_.blocks[row.block].source;
            if (source) on_navigate(*source);
            break;
        }
    }
    return true;
}
bool DocumentView::on_wheel(const platform::WheelEvent& event) {
    const float amount = event.dy * measurer_->line_height() * 3;
    if (event.x < bounds().x + navigation_width_) navigation_scroll_ -= amount;
    else scroll_ -= amount;
    clamp_scroll(); ++revision_; request_redraw(); return true;
}
}
