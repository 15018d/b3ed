// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "ui/terminal_view.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace b3ed::ui {
namespace {
using namespace std::chrono_literals;
constexpr auto kBlink = 530ms;
terminal::Key terminal_key(platform::Key key) {
    using platform::Key;
    using Terminal = terminal::Key;
    switch (key) {
        case Key::Enter:
            return Terminal::Enter;
        case Key::Escape:
            return Terminal::Escape;
        case Key::Tab:
            return Terminal::Tab;
        case Key::Backspace:
            return Terminal::Backspace;
        case Key::Delete:
            return Terminal::Delete;
        case Key::Insert:
            return Terminal::Insert;
        case Key::Up:
            return Terminal::Up;
        case Key::Down:
            return Terminal::Down;
        case Key::Left:
            return Terminal::Left;
        case Key::Right:
            return Terminal::Right;
        case Key::Home:
            return Terminal::Home;
        case Key::End:
            return Terminal::End;
        case Key::PageUp:
            return Terminal::PageUp;
        case Key::PageDown:
            return Terminal::PageDown;
        default:
            if (key >= Key::F1 && key <= Key::F12)
                return static_cast<Terminal>(static_cast<int>(Terminal::F1) +
                                             static_cast<int>(key) - static_cast<int>(Key::F1));
            return Terminal::Char;
    }
}
}  // namespace
TerminalView::TerminalView(FontMeasurer& measurer, Clipboard& clipboard)
    : measurer_(&measurer), clipboard_(&clipboard) {}
void TerminalView::attach(terminal::Session* session) {
    session_ = session;
    snapshot_.reset();
    scrollback_ = 0;
    anchor_.reset();
    head_.reset();
    input_error_.clear();
    preedit_.clear();
    ++revision_;
    if (session_) session_->resize(rows_, columns_);
    poll();
}
render::Rect TerminalView::text_area() const {
    const auto& b = bounds();
    const float header = std::round(measurer_->line_height() * 1.5F);
    const float pad = std::round(measurer_->cell_width());
    return {b.x + pad, b.y + header, std::max(0.0F, b.w - pad * 2), std::max(0.0F, b.h - header)};
}
void TerminalView::layout() {
    const auto area = text_area();
    const int rows = std::clamp(static_cast<int>(area.h / measurer_->line_height()), 1,
                                terminal::Model::kMaxRows);
    const int columns = std::clamp(static_cast<int>(area.w / measurer_->cell_width()), 1,
                                   terminal::Model::kMaxColumns);
    if (rows == rows_ && columns == columns_) return;
    rows_ = rows;
    columns_ = columns;
    if (session_) session_->resize(rows, columns);
    ++revision_;
}
std::size_t TerminalView::first_row() const {
    if (!snapshot_ || !snapshot_->frame) return 0;
    const auto maximum = snapshot_->frame->screen_start();
    return maximum - std::min(scrollback_, maximum);
}
void TerminalView::poll() {
    if (!session_) return;
    auto next = session_->snapshot();
    if (next == snapshot_) return;
    if (next->frame && snapshot_ && snapshot_->frame) {
        const auto& old = *snapshot_->frame;
        if (old.alternate != next->frame->alternate) {
            scrollback_ = 0;
            anchor_.reset();
            head_.reset();
        } else if (scrollback_ > 0) {
            const auto top = old.first_line + first_row();
            const auto& fresh = *next->frame;
            const auto row =
                top > fresh.first_line
                    ? std::min<std::uint64_t>(top - fresh.first_line, fresh.screen_start())
                    : 0;
            scrollback_ = fresh.screen_start() - static_cast<std::size_t>(row);
        }
    }
    snapshot_ = std::move(next);
    ++revision_;
}
bool TerminalView::on_text(std::string_view text) {
    if (std::exchange(suppress_text_, false)) return true;
    if (!session_) return true;
    preedit_.clear();
    scrollback_ = 0;
    anchor_.reset();
    head_.reset();
    input_error_ = session_->text(text) ? "" : "Terminal is closed or its input queue is full";
    ++revision_;
    return true;
}
bool TerminalView::on_text_editing(const platform::TextEditingEvent& event) {
    suppress_text_ = false;
    preedit_ = event.text;
    ++revision_;
    return true;
}
bool TerminalView::key(const platform::KeyEvent& event) {
    if (!event.down) return true;
    const unsigned modifiers = event.mods;
    suppress_text_ = event.key == platform::Key::Char &&
                     (modifiers & (static_cast<unsigned>(platform::kModCtrl) | platform::kModAlt));
    if (event.key == platform::Key::Char &&
        !(modifiers &
          (static_cast<unsigned>(platform::kModCtrl) | platform::kModAlt | platform::kModSuper)))
        return true;
    if (event.mods & platform::kModSuper) return true;
    terminal::Input input;
    input.key = terminal_key(event.key);
    input.character = event.ch;
    if (event.key == platform::Key::Unknown) return true;
    input.modifiers = static_cast<std::uint8_t>(((event.mods & platform::kModShift) ? 1U : 0U) |
                                                ((event.mods & platform::kModAlt) ? 2U : 0U) |
                                                ((event.mods & platform::kModCtrl) ? 4U : 0U));
    scrollback_ = 0;
    anchor_.reset();
    head_.reset();
    if (session_ && !session_->key(input))
        input_error_ = "Terminal is closed or its input queue is full";
    ++revision_;
    return true;
}
void TerminalView::copy() {
    if (snapshot_ && snapshot_->frame && anchor_ && head_ && *anchor_ != *head_)
        clipboard_->set_text(terminal::selected_text(*snapshot_->frame, *anchor_, *head_));
}
void TerminalView::paste() {
    if (!session_) return;
    const auto text = clipboard_->text();
    input_error_ = session_->paste(text) ? "" : "Terminal is closed or its input queue is full";
    scrollback_ = 0;
    anchor_.reset();
    head_.reset();
    ++revision_;
}
void TerminalView::select_all() {
    if (!snapshot_ || !snapshot_->frame) return;
    const auto& frame = *snapshot_->frame;
    anchor_ = terminal::Position{frame.first_line, 0};
    head_ = terminal::Position{frame.first_line + frame.lines.size() - 1, frame.columns};
    ++revision_;
}
void TerminalView::scroll(int lines) {
    if (!snapshot_ || !snapshot_->frame || snapshot_->frame->alternate) return;
    const auto maximum = static_cast<long long>(snapshot_->frame->screen_start());
    scrollback_ = static_cast<std::size_t>(
        std::clamp(static_cast<long long>(scrollback_) + lines, 0LL, maximum));
    ++revision_;
}
terminal::Position TerminalView::position(float x, float y) const {
    if (!snapshot_ || !snapshot_->frame) return {};
    const auto& frame = *snapshot_->frame;
    const auto area = text_area();
    const int row =
        std::clamp(static_cast<int>((y - area.y) / measurer_->line_height()), 0, frame.rows - 1);
    const auto line = std::min(first_row() + static_cast<std::size_t>(row), frame.lines.size() - 1);
    int column = std::clamp(static_cast<int>(std::round((x - area.x) / measurer_->cell_width())), 0,
                            frame.columns);
    const auto& cells = *frame.lines[line];
    if (column > 0 && std::cmp_less(column, cells.size()) &&
        cells[static_cast<std::size_t>(column)].width == 0)
        --column;
    return {frame.first_line + line, column};
}
bool TerminalView::on_mouse_down(const platform::MouseButtonEvent& event) {
    const auto area = text_area();
    if (event.y < area.y) {
        const float cell = measurer_->cell_width();
        if (event.x > bounds().right() - (cell * 8)) {
            if (on_close) on_close();
        } else if (event.x > bounds().right() - (cell * 15)) {
            if (on_hide) on_hide();
        } else if (event.x > bounds().right() - (cell * 26)) {
            if (on_restart) on_restart();
        }
        return false;
    }
    if (event.button == platform::MouseButton::Middle) {
        if (session_) session_->paste(clipboard_->primary_text());
        return false;
    }
    if (event.button != platform::MouseButton::Left) return false;
    anchor_ = position(event.x, event.y);
    head_ = anchor_;
    dragging_ = true;
    if (event.clicks >= 2) {
        anchor_->column = 0;
        head_->column = snapshot_ && snapshot_->frame ? snapshot_->frame->columns : columns_;
    }
    ++revision_;
    return true;
}
void TerminalView::on_mouse_drag(const platform::MouseMoveEvent& event) {
    if (!dragging_) return;
    head_ = position(event.x, event.y);
    ++revision_;
}
void TerminalView::on_mouse_up(const platform::MouseButtonEvent& /*unused*/) {
    dragging_ = false;
    if (snapshot_ && snapshot_->frame && anchor_ && head_ && *anchor_ != *head_)
        clipboard_->set_primary_text(terminal::selected_text(*snapshot_->frame, *anchor_, *head_));
}
bool TerminalView::on_wheel(const platform::WheelEvent& event) {
    scroll(static_cast<int>(std::round(event.dy * 3)));
    return true;
}
void TerminalView::on_focus_changed(bool focused) {
    if (!focused) preedit_.clear();
    on_activity();
}
void TerminalView::on_activity() {
    blink_start_ = Clock::now();
    ++revision_;
}
std::optional<Widget::Clock::time_point> TerminalView::next_tick() const {
    if (!focused() || !blink_ || Clock::now() - blink_start_ >= 30s) return std::nullopt;
    return blink_start_ + (((Clock::now() - blink_start_) / kBlink) + 1) * kBlink;
}
void TerminalView::tick(Clock::time_point /*unused*/) {
    request_redraw();
}
render::Rect TerminalView::caret_rect() const {
    const auto area = text_area();
    if (!snapshot_ || !snapshot_->frame)
        return {area.x, area.y, measurer_->cell_width(), measurer_->line_height()};
    const auto& frame = *snapshot_->frame;
    return {
        area.x + (static_cast<float>(frame.cursor_column) * measurer_->cell_width()),
        area.y + (static_cast<float>(frame.cursor_row) * measurer_->line_height()),
        measurer_->cell_width(),
        measurer_->line_height(),
    };
}
void TerminalView::paint_cell(PaintContext& context, const terminal::Cell& cell,
                              render::Rect rectangle, bool selected) {
    auto foreground = render::Color::rgb(terminal::cell_foreground(cell, context.theme.terminal));
    auto background = render::Color::rgb(terminal::cell_background(cell, context.theme.terminal));
    if (cell.attributes & 8U) std::swap(foreground, background);
    context.renderer.fill_rect(rectangle, selected ? context.theme.selection : background);
    if (cell.width == 0) return;
    const std::string text = terminal::cell_text(cell);
    if (text.empty() || text == " ") return;
    const auto& layout = measurer_->layout(text);
    const auto& metrics = measurer_->font().metrics();
    const float baseline =
        rectangle.y +
        std::round(((rectangle.h - metrics.ascent - metrics.descent) / 2) + metrics.ascent);
    const bool clip = layout.width > rectangle.w + 0.5F;
    if (clip) context.renderer.push_clip(rectangle);
    for (const auto& glyph : layout.glyphs) {
        const auto& font = measurer_->fonts().font(glyph.font);
        context.glyphs.draw_glyph(font, glyph.id, rectangle.x + glyph.x, baseline, glyph.y_offset,
                                  foreground);
        if (cell.attributes & 1U)
            context.glyphs.draw_glyph(font, glyph.id, rectangle.x + glyph.x + 0.5F, baseline,
                                      glyph.y_offset, foreground);
    }
    if (cell.attributes & 2U)
        context.renderer.fill_rect({rectangle.x, baseline + 1, rectangle.w, 1}, foreground);
    if (cell.attributes & 16U)
        context.renderer.fill_rect(
            {rectangle.x, rectangle.y + (rectangle.h * 0.5F), rectangle.w, 1}, foreground);
    if (clip) context.renderer.pop_clip();
}
void TerminalView::paint_cells(PaintContext& context) {
    if (!snapshot_ || !snapshot_->frame) return;
    const auto& frame = *snapshot_->frame;
    const auto area = text_area();
    auto begin = anchor_.value_or(terminal::Position{});
    auto end = head_.value_or(begin);
    if (end < begin) std::swap(begin, end);
    const float cell_width = measurer_->cell_width();
    const float height = measurer_->line_height();
    for (int row = 0; row < frame.rows; ++row) {
        const auto index = first_row() + static_cast<std::size_t>(row);
        if (index >= frame.lines.size()) break;
        const auto& cells = *frame.lines[index];
        for (int column = 0; column < frame.columns && std::cmp_less(column, cells.size());
             ++column) {
            const auto& cell = cells[static_cast<std::size_t>(column)];
            if (cell.width == 0) continue;
            const terminal::Position point{frame.first_line + index, column};
            paint_cell(context, cell,
                       {
                           area.x + (static_cast<float>(column) * cell_width),
                           area.y + (static_cast<float>(row) * height),
                           cell_width * std::max(1.0F, static_cast<float>(cell.width)),
                           height,
                       },
                       anchor_ && head_ && point >= begin && point < end);
        }
    }
    const bool blink_visible = !blink_ || context.now - blink_start_ >= 30s ||
                               ((context.now - blink_start_) / kBlink) % 2 == 0;
    if (focused() && snapshot_->state == terminal::State::Running && scrollback_ == 0 &&
        frame.cursor_visible && blink_visible) {
        auto caret = caret_rect();
        caret.h = std::max(2.0F, std::round(height * 0.12F));
        caret.y += height - caret.h;
        context.renderer.fill_rect(caret, context.theme.caret);
    }
    if (!preedit_.empty() && focused() && scrollback_ == 0) {
        const auto caret = caret_rect();
        context.glyphs.draw_text(measurer_->font(), preedit_, caret.x, caret.y + (height * 0.8F),
                                 render::Color::rgb(context.theme.terminal.foreground));
    }
}
void TerminalView::paint(PaintContext& context) {
    const auto& bounds = this->bounds();
    const auto area = text_area();
    context.renderer.push_clip(bounds);
    context.renderer.fill_rect(bounds, render::Color::rgb(context.theme.terminal.background));
    context.renderer.fill_rect({bounds.x, bounds.y, bounds.w, area.y - bounds.y},
                               context.theme.panel_background);
    std::string title = "TERMINAL";
    if (snapshot_) {
        if (snapshot_->state == terminal::State::Starting)
            title += "  Starting...";
        else if (snapshot_->state == terminal::State::Exited)
            title += std::format("  Exited ({})", snapshot_->exit_code);
        else if (snapshot_->state == terminal::State::Failed)
            title += "  Failed";
        else if (snapshot_->frame && !snapshot_->frame->title.empty())
            title += "  " + snapshot_->frame->title;
        if (!snapshot_->error.empty()) title += "  " + snapshot_->error;
    }
    if (!input_error_.empty()) title += "  " + input_error_;
    const float cell = measurer_->cell_width();
    context.renderer.push_clip(
        {bounds.x, bounds.y, std::max(0.0F, bounds.w - cell * 27), area.y - bounds.y});
    context.glyphs.draw_text(measurer_->font(), title, bounds.x + cell,
                             bounds.y + measurer_->line_height(), context.theme.text);
    context.renderer.pop_clip();
    context.glyphs.draw_text(measurer_->font(), "[Restart] [Hide] [Close]",
                             bounds.right() - (cell * 26), bounds.y + measurer_->line_height(),
                             context.theme.status_text);
    context.renderer.push_clip(area);
    paint_cells(context);
    context.renderer.pop_clip();
    context.renderer.pop_clip();
}
}  // namespace b3ed::ui
