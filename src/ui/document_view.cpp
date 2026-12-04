// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "ui/document_view.hpp"

#include <algorithm>
#include <cmath>

#include "ui/editor_controller.hpp"
#include "ui/status_bar.hpp"
namespace b3ed::ui {
namespace {
std::string plain(const std::vector<plugins::DocumentSpan>& spans) {
    std::string text;
    for (const auto& span : spans) text += span.text;
    return text;
}
std::string block_key(const plugins::DocumentBlock& block) {
    auto text = plain(block.spans);
    for (const auto& cell : block.cells) text += plain(cell) + '\t';
    text.resize(std::min(text.size(), std::size_t{128}));
    return std::to_string(static_cast<int>(block.kind)) + ":" + text;
}
}  // namespace
DocumentView::DocumentView(const plugins::DocumentViewSpec& spec, FontMeasurer& measurer,
                           Clipboard* clipboard)
    : measurer_(&measurer), clipboard_(clipboard) {
    set_document(spec, true);
}
std::optional<DocumentView::Anchor> DocumentView::anchor() const {
    for (const auto& row : rows_) {
        if (row.y + row.height <= scroll_ || row.block >= spec_.blocks.size()) continue;
        const auto& block = spec_.blocks[row.block];
        const auto first = std::ranges::find(rows_, row.block, &Row::block);
        return Anchor{block_key(block), block.source ? block.source->start : 0, scroll_ - first->y};
    }
    return std::nullopt;
}
void DocumentView::restore_anchor(const std::optional<Anchor>& saved) {
    if (!saved) return;
    std::optional<std::size_t> selected;
    std::size_t distance = std::numeric_limits<std::size_t>::max();
    for (std::size_t i = 0; i < spec_.blocks.size(); ++i) {
        const auto& block = spec_.blocks[i];
        if (block_key(block) != saved->text) continue;
        const auto start = block.source ? block.source->start : 0;
        const auto difference =
            start > saved->source ? start - saved->source : saved->source - start;
        if (difference < distance) {
            selected = i;
            distance = difference;
        }
    }
    if (!selected) return;
    const auto row = std::ranges::find(rows_, *selected, &Row::block);
    if (row != rows_.end()) scroll_ = row->y + saved->delta;
}
void DocumentView::set_document(const plugins::DocumentViewSpec& spec, bool reset_scroll) {
    const auto saved = reset_scroll ? std::nullopt : anchor();
    spec_ = spec;
    layout_width_ = -1;
    ++revision_;
    anchor_ = 0;
    head_ = 0;
    pressed_block_.reset();
    if (reset_scroll) {
        scroll_ = 0;
        navigation_scroll_ = 0;
        selected_navigation_ = 0;
        navigation_focus_ = true;
    }
    selected_navigation_ =
        std::min(selected_navigation_, spec_.navigation.empty() ? 0 : spec_.navigation.size() - 1);
    navigation_.clear();
    std::string group;
    for (std::size_t i = 0; i < spec_.navigation.size(); ++i) {
        const auto& item = spec_.navigation[i];
        if (item.group != group) {
            group = item.group;
            navigation_.push_back({group, std::nullopt});
        }
        navigation_.push_back({item.label, i});
    }
    rebuild();
    restore_anchor(saved);
    clamp_scroll();
    request_redraw();
}
void DocumentView::layout() {
    if (layout_width_ != bounds().w || font_revision_ != measurer_->revision()) {
        const auto saved = anchor();
        rebuild();
        restore_anchor(saved);
    }
    clamp_scroll();
}
void DocumentView::toggle_navigation() {
    layout();
    const auto saved = anchor();
    navigation_expanded_ = !navigation_visible();
    rebuild();
    restore_anchor(saved);
    clamp_scroll();
    ++revision_;
    request_redraw();
}
const render::Font* DocumentView::scaled_font(const render::Font& font, float scale) {
    if (scale == 1) return &font;
    const auto size = static_cast<int>(std::lround(font.size() * scale * 64));
    const auto key = std::pair{font.id(), size};
    if (const auto found = scaled_fonts_.find(key); found != scaled_fonts_.end())
        return &found->second;
    if (scaled_fonts_.size() >= 64) return nullptr;
    auto scaled = font.resized(static_cast<float>(size) / 64);
    if (!scaled) return nullptr;
    return &scaled_fonts_.emplace(key, std::move(*scaled)).first->second;
}
std::vector<DocumentView::Part> DocumentView::wrap(const std::vector<plugins::DocumentSpan>& spans,
                                                   float width, std::size_t offset, float x) {
    const auto text = plain(spans);
    std::vector<std::pair<std::size_t, plugins::SpanStyle>> styles;
    std::size_t byte = 0;
    for (const auto& span : spans) {
        styles.emplace_back(byte, span.style);
        byte += span.text.size();
    }
    std::vector<Part> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto newline = text.find('\n', start);
        const auto end = newline == std::string::npos ? text.size() : newline;
        const auto content = std::string_view(text).substr(start, end - start);
        const auto& shaped = measurer_->layout(content);
        std::size_t row_start = 0;
        while (row_start <= content.size()) {
            const float origin = shaped.x_of(row_start);
            const auto first = std::ranges::upper_bound(
                shaped.carets, static_cast<std::uint32_t>(row_start), {}, &LineLayout::Caret::byte);
            auto stop = first;
            while (stop != shaped.carets.end() && (stop->x - origin <= width || stop == first))
                ++stop;
            auto row_end = stop == shaped.carets.end() ? content.size() : (stop - 1)->byte;
            if (row_end < content.size()) {
                const auto space = content.rfind(' ', row_end);
                if (space != std::string_view::npos && space > row_start) {
                    const auto boundary = std::ranges::lower_bound(
                        shaped.carets, static_cast<std::uint32_t>(space + 1), {},
                        &LineLayout::Caret::byte);
                    if (boundary != shaped.carets.end() && boundary->byte <= row_end)
                        row_end = boundary->byte;
                }
            }
            if (row_end <= row_start && !content.empty()) row_end = content.size();
            Part part;
            part.text = content.substr(row_start, row_end - row_start);
            part.offset = offset + start + row_start;
            part.x = x;
            part.width = width;
            const auto absolute = start + row_start;
            auto style = plugins::SpanStyle::Normal;
            for (const auto& [at, value] : styles) {
                if (at <= absolute)
                    style = value;
                else if (at < start + row_end)
                    part.styles.emplace_back(at - absolute, value);
            }
            part.styles.insert(part.styles.begin(), {0, style});
            parts.push_back(std::move(part));
            if (row_end >= content.size()) break;
            row_start = row_end;
        }
        if (newline == std::string::npos) break;
        start = end + 1;
    }
    return parts;
}
void DocumentView::rebuild() {
    layout_width_ = bounds().w;
    if (font_revision_ != measurer_->revision()) scaled_fonts_.clear();
    font_revision_ = measurer_->revision();
    rows_.clear();
    copy_text_.clear();
    const float cell = measurer_->cell_width();
    const float line = measurer_->line_height();
    const bool outline = navigation_expanded_.value_or(bounds().w >= cell * 60);
    navigation_width_ =
        navigation_.empty() || !outline ? 0 : std::min(bounds().w * 0.35F, cell * 20);
    if (navigation_width_ == 0 && bounds().w > 0) navigation_focus_ = false;
    const float width = std::max(cell, bounds().w - navigation_width_ - (cell * 4));
    float y = line * 0.7F;
    for (std::size_t index = 0; index < spec_.blocks.size(); ++index) {
        const auto& block = spec_.blocks[index];
        float scale = 1;
        if (block.kind == plugins::BlockKind::Heading) {
            scale = std::max(1.05F, 1.65F - (static_cast<float>(block.level) * 0.1F));
            y += line * 0.4F;
        }
        float indent = 0;
        if (block.kind == plugins::BlockKind::Quote) indent = cell * 2;
        if (block.kind == plugins::BlockKind::List)
            indent = static_cast<float>(block.level - 1) * cell * 2;
        const float height = line * scale * 1.15F;
        if (!block.cells.empty()) {
            const float column = width / static_cast<float>(block.cells.size());
            std::vector<std::vector<Part>> columns;
            std::size_t count = 1;
            for (std::size_t i = 0; i < block.cells.size(); ++i) {
                auto parts = wrap(block.cells[i], std::max(cell, column - cell), copy_text_.size(),
                                  static_cast<float>(i) * column);
                copy_text_ += plain(block.cells[i]);
                copy_text_ += i + 1 == block.cells.size() ? '\n' : '\t';
                count = std::max(count, parts.size());
                columns.push_back(std::move(parts));
            }
            for (std::size_t i = 0; i < count; ++i) {
                Row row;
                row.block = index;
                row.y = y;
                row.height = height;
                for (auto& parts : columns)
                    if (i < parts.size()) row.parts.push_back(std::move(parts[i]));
                rows_.push_back(std::move(row));
                y += height;
            }
        } else {
            auto parts =
                wrap(block.spans, std::max(cell, (width - indent) / scale), copy_text_.size(), 0);
            copy_text_ += plain(block.spans);
            copy_text_ += '\n';
            for (auto& part : parts) {
                Row row;
                row.parts.push_back(std::move(part));
                row.block = index;
                row.y = y;
                row.height = height;
                row.indent = indent;
                row.scale = scale;
                rows_.push_back(std::move(row));
                y += height;
            }
        }
        y += line *
             (block.kind == plugins::BlockKind::List || block.kind == plugins::BlockKind::TableRow
                  ? 0.15F
                  : 0.5F);
        if (block.kind != plugins::BlockKind::List && block.kind != plugins::BlockKind::TableRow)
            copy_text_ += '\n';
    }
    content_height_ = y + line;
    anchor_ = std::min(anchor_, copy_text_.size());
    head_ = std::min(head_, copy_text_.size());
}
void DocumentView::clamp_scroll() {
    scroll_ = std::clamp(scroll_, 0.0F, std::max(0.0F, content_height_ - bounds().h));
    navigation_scroll_ = std::clamp(
        navigation_scroll_, 0.0F,
        std::max(0.0F, (static_cast<float>(navigation_.size()) * measurer_->line_height() * 1.4F) -
                           bounds().h));
}
void DocumentView::navigate(std::size_t index) {
    if (index >= spec_.navigation.size()) return;
    selected_navigation_ = index;
    const auto source = spec_.navigation[index].source;
    for (const auto& row : rows_) {
        const auto range = spec_.blocks[row.block].source;
        if (range && range->start <= source.start && source.start < range->finish) {
            scroll_ = row.y;
            break;
        }
    }
    clamp_scroll();
    ++revision_;
    request_redraw();
    if (on_navigate) on_navigate(source);
}
void DocumentView::perform(Action action) {
    layout();
    const float line = measurer_->line_height();
    switch (action) {
        case Action::Previous:
        case Action::Next:
            if (navigation_focus_ && !spec_.navigation.empty()) {
                if (action == Action::Previous && selected_navigation_ > 0) --selected_navigation_;
                if (action == Action::Next && selected_navigation_ + 1 < spec_.navigation.size())
                    ++selected_navigation_;
                for (std::size_t i = 0; i < navigation_.size(); ++i)
                    if (navigation_[i].item == selected_navigation_) {
                        const float top = static_cast<float>(i) * line * 1.4F;
                        navigation_scroll_ = std::min(navigation_scroll_, top);
                        if (top + (line * 1.4F) > navigation_scroll_ + bounds().h)
                            navigation_scroll_ = top + (line * 1.4F) - bounds().h;
                        break;
                    }
            } else {
                scroll_ += action == Action::Previous ? -line : line;
            }
            break;
        case Action::Activate:
            if (navigation_focus_) navigate(selected_navigation_);
            break;
        case Action::FocusNext:
            navigation_focus_ = !navigation_focus_;
            if (navigation_focus_ && has_navigation() && !navigation_visible()) {
                navigation_expanded_ = true;
                rebuild();
            }
            break;
        case Action::PageUp:
            scroll_ -= bounds().h * 0.9F;
            break;
        case Action::PageDown:
            scroll_ += bounds().h * 0.9F;
            break;
        case Action::Start:
            if (navigation_focus_) {
                selected_navigation_ = 0;
                navigation_scroll_ = 0;
            } else {
                scroll_ = 0;
            }
            break;
        case Action::End:
            if (navigation_focus_ && !spec_.navigation.empty()) {
                selected_navigation_ = spec_.navigation.size() - 1;
                navigation_scroll_ = static_cast<float>(navigation_.size()) * line * 1.4F;
            } else {
                scroll_ = content_height_;
            }
            break;
        case Action::SelectAll:
            anchor_ = 0;
            head_ = copy_text_.size();
            navigation_focus_ = false;
            break;
        case Action::Copy:
            if (clipboard_ && anchor_ != head_)
                clipboard_->set_text(
                    std::string_view(copy_text_)
                        .substr(std::min(anchor_, head_),
                                std::max(anchor_, head_) - std::min(anchor_, head_)));
            break;
    }
    clamp_scroll();
    ++revision_;
    request_redraw();
}
void DocumentView::paint(PaintContext& context) {
    layout();
    const auto& b = bounds();
    const float cell = measurer_->cell_width();
    const float line = measurer_->line_height();
    context.renderer.fill_rect(b, context.theme.background);
    if (navigation_width_ > 0) {
        const render::Rect nav{b.x, b.y, navigation_width_, b.h};
        context.renderer.fill_rect(nav, context.theme.panel_background);
        context.renderer.push_clip(nav);
        for (std::size_t i = 0; i < navigation_.size(); ++i) {
            const auto& item = navigation_[i];
            const float y = b.y + (static_cast<float>(i) * line * 1.4F) - navigation_scroll_;
            if (y + line < b.y || y > b.bottom()) continue;
            if (item.item == selected_navigation_ && navigation_focus_ && focused())
                context.renderer.fill_rect({b.x, y, navigation_width_, line * 1.4F},
                                           context.theme.selection);
            const auto color = item.item ? context.theme.text : context.theme.tab_accent;
            measurer_->draw_text(context.glyphs, fit_text(*measurer_, item.text, std::max(0.0F, navigation_width_ - (cell * 2))),
                b.x + cell, y + measurer_->font().metrics().ascent + (line * 0.2F), color);
        }
        context.renderer.pop_clip();
    }
    const render::Rect content{
        b.x + navigation_width_,
        b.y,
        std::max(0.0F, b.w - navigation_width_),
        b.h,
    };
    context.renderer.push_clip(content);
    for (const auto& row : rows_) {
        const float y = b.y + row.y - scroll_;
        if (y + row.height < b.y || y > b.bottom()) continue;
        const auto& block = spec_.blocks[row.block];
        const float origin = content.x + (cell * 2) + row.indent;
        if (block.kind == plugins::BlockKind::Rule) {
            context.renderer.fill_rect(
                {origin, y + (line / 2), std::max(0.0F, content.right() - cell - origin), 1},
                context.theme.panel_border);
            continue;
        }
        if (block.kind == plugins::BlockKind::Code || block.kind == plugins::BlockKind::TableRow)
            context.renderer.fill_rect(
                {content.x + cell, y, std::max(0.0F, content.w - (cell * 2)), row.height},
                context.theme.current_line);
        if (block.kind == plugins::BlockKind::Quote)
            context.renderer.fill_rect({content.x + cell, y, 2, row.height},
                                       context.theme.tab_accent);
        for (const auto& part : row.parts) {
            const float x = origin + part.x;
            const auto& shaped = measurer_->layout(part.text);
            const float baseline = y + (measurer_->font().metrics().ascent * row.scale);
            context.renderer.push_clip({x, y, part.width * row.scale, row.height});
            const auto first = std::max(part.offset, std::min(anchor_, head_));
            const auto last = std::min(part.offset + part.text.size(), std::max(anchor_, head_));
            if (first < last) {
                const float left = shaped.x_of(first - part.offset) * row.scale;
                const float right = shaped.x_of(last - part.offset) * row.scale;
                context.renderer.fill_rect({x + left, y, std::max(0.0F, right - left), row.height},
                                           context.theme.selection);
            }
            for (const auto& glyph : shaped.glyphs) {
                auto style = plugins::SpanStyle::Normal;
                for (const auto& [at, value] : part.styles) {
                    if (at > glyph.byte) break;
                    style = value;
                }
                auto color = context.theme.text;
                if (style == plugins::SpanStyle::Link || style == plugins::SpanStyle::Emphasis)
                    color = context.theme.tab_accent;
                if (style == plugins::SpanStyle::Code) color = context.theme.icon_folder;
                const auto& font = measurer_->fonts().font(glyph.font);
                const auto* raster_font = scaled_font(font, row.scale);
                const float bitmap_scale = raster_font ? 1 : row.scale;
                const auto& entry =
                    context.glyphs.get(raster_font ? *raster_font : font, glyph.id, 0);
                if (entry.rect.w <= 0) continue;
                const render::Rect dest{
                    x + (glyph.x * row.scale) + (static_cast<float>(entry.left) * bitmap_scale),
                    baseline - (glyph.y_offset * row.scale) -
                        (static_cast<float>(entry.top) * bitmap_scale),
                    static_cast<float>(entry.rect.w) * bitmap_scale,
                    static_cast<float>(entry.rect.h) * bitmap_scale,
                };
                context.renderer.draw_mask(dest, entry.rect, color);
                if (style == plugins::SpanStyle::Strong ||
                    block.kind == plugins::BlockKind::Heading)
                    context.renderer.draw_mask({dest.x + 0.6F, dest.y, dest.w, dest.h}, entry.rect,
                                               color);
                if (style == plugins::SpanStyle::Strike)
                    context.renderer.fill_rect(
                        {x + (glyph.x * row.scale), baseline - (line * 0.3F), cell * row.scale, 1},
                        color);
            }
            context.renderer.pop_clip();
            if (!block.cells.empty() && part.x > 0)
                context.renderer.fill_rect({x - (cell * 0.5F), y, 1, row.height},
                                           context.theme.panel_border);
        }
    }
    context.renderer.pop_clip();
    if (content_height_ > b.h && b.h > 0) {
        const float height = std::max(12.0F, b.h * b.h / content_height_);
        const float top =
            b.y + (scroll_ / std::max(1.0F, content_height_ - b.h) * std::max(0.0F, b.h - height));
        context.renderer.fill_rect({b.right() - 3, top, 3, height}, context.theme.panel_border);
    }
}
std::size_t DocumentView::hit(float x, float y) const {
    if (rows_.empty()) return 0;
    const Row* selected = &rows_.back();
    const float point = y - bounds().y + scroll_;
    for (const auto& row : rows_)
        if (point < row.y + row.height) {
            selected = &row;
            break;
        }
    const float left =
        bounds().x + navigation_width_ + (measurer_->cell_width() * 2) + selected->indent;
    for (std::size_t i = 0; i < selected->parts.size(); ++i) {
        const auto& part = selected->parts[i];
        if (i + 1 == selected->parts.size() || x < left + selected->parts[i + 1].x)
            return part.offset +
                   measurer_->layout(part.text).hit((x - left - part.x) / selected->scale);
    }
    return copy_text_.size();
}
bool DocumentView::on_mouse_down(const platform::MouseButtonEvent& event) {
    if (event.button != platform::MouseButton::Left) return false;
    layout();
    pressed_block_.reset();
    if (event.x < bounds().x + navigation_width_) {
        navigation_focus_ = true;
        const auto index =
            static_cast<std::size_t>(std::max(0.0F, event.y - bounds().y + navigation_scroll_) /
                                     (measurer_->line_height() * 1.4F));
        const auto item = index < navigation_.size() ? navigation_[index].item : std::nullopt;
        if (item) navigate(*item);
    } else {
        navigation_focus_ = false;
        anchor_ = hit(event.x, event.y);
        head_ = anchor_;
        const float y = event.y - bounds().y + scroll_;
        for (const auto& row : rows_)
            if (y >= row.y && y < row.y + row.height) {
                pressed_block_ = row.block;
                break;
            }
    }
    ++revision_;
    request_redraw();
    return true;
}
void DocumentView::on_mouse_drag(const platform::MouseMoveEvent& event) {
    if (navigation_focus_) return;
    if (event.y < bounds().y) scroll_ -= measurer_->line_height();
    if (event.y > bounds().bottom()) scroll_ += measurer_->line_height();
    clamp_scroll();
    head_ = hit(event.x, event.y);
    ++revision_;
    request_redraw();
}
void DocumentView::on_mouse_up(const platform::MouseButtonEvent& event) {
    if (event.button != platform::MouseButton::Left) return;
    const auto block = std::exchange(pressed_block_, std::nullopt);
    if (anchor_ != head_) {
        if (clipboard_)
            clipboard_->set_primary_text(
                std::string_view(copy_text_)
                    .substr(std::min(anchor_, head_),
                            std::max(anchor_, head_) - std::min(anchor_, head_)));
    } else if (block && *block < spec_.blocks.size() && on_navigate) {
        const auto source = spec_.blocks[*block].source;
        if (source) on_navigate(*source);
    }
}
bool DocumentView::on_wheel(const platform::WheelEvent& event) {
    const float amount = event.dy * measurer_->line_height() * 3;
    if (event.x < bounds().x + navigation_width_)
        navigation_scroll_ -= amount;
    else
        scroll_ -= amount;
    clamp_scroll();
    ++revision_;
    request_redraw();
    return true;
}
}  // namespace b3ed::ui
