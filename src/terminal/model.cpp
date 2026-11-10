// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "terminal/model.hpp"

#include <vterm.h>

#include <algorithm>
#include <deque>
#include <utility>

#include "core/utf8.hpp"

namespace b3ed::terminal {
namespace {
std::uint32_t rgb(VTermScreen const* screen, VTermColor color) {
    vterm_screen_convert_color_to_rgb(screen, &color);
    return (std::uint32_t{color.rgb.red} << 16U) | (std::uint32_t{color.rgb.green} << 8U) |
           color.rgb.blue;
}
std::uint8_t default_color(const VTermColor& color) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&color)) return 1;
    if (VTERM_COLOR_IS_DEFAULT_BG(&color)) return 2;
    return 0;
}
VTermColor restore_color(std::uint32_t rgb, std::uint16_t index, std::uint8_t fallback) {
    VTermColor color{};
    if (index < 256) vterm_color_indexed(&color, static_cast<std::uint8_t>(index));
    else vterm_color_rgb(&color, static_cast<std::uint8_t>(rgb >> 16U),
                         static_cast<std::uint8_t>(rgb >> 8U), static_cast<std::uint8_t>(rgb));
    if (fallback == 1) color.type |= VTERM_COLOR_DEFAULT_FG;
    if (fallback == 2) color.type |= VTERM_COLOR_DEFAULT_BG;
    return color;
}
std::uint32_t resolve_color(std::uint32_t rgb, std::uint16_t index, std::uint8_t fallback,
                            const Palette& palette) {
    if (fallback == 1) return palette.foreground;
    if (fallback == 2) return palette.background;
    return index < 16 ? palette.ansi[index] : rgb;
}
VTermKey vterm_key(Key key) {
    switch (key) {
        case Key::Enter:
            return VTERM_KEY_ENTER;
        case Key::Tab:
            return VTERM_KEY_TAB;
        case Key::Backspace:
            return VTERM_KEY_BACKSPACE;
        case Key::Escape:
            return VTERM_KEY_ESCAPE;
        case Key::Up:
            return VTERM_KEY_UP;
        case Key::Down:
            return VTERM_KEY_DOWN;
        case Key::Left:
            return VTERM_KEY_LEFT;
        case Key::Right:
            return VTERM_KEY_RIGHT;
        case Key::Insert:
            return VTERM_KEY_INS;
        case Key::Delete:
            return VTERM_KEY_DEL;
        case Key::Home:
            return VTERM_KEY_HOME;
        case Key::End:
            return VTERM_KEY_END;
        case Key::PageUp:
            return VTERM_KEY_PAGEUP;
        case Key::PageDown:
            return VTERM_KEY_PAGEDOWN;
        default:
            if (key >= Key::F1 && key <= Key::F12)
                return static_cast<VTermKey>(VTERM_KEY_FUNCTION_0 + 1 + static_cast<int>(key) -
                                             static_cast<int>(Key::F1));
            return VTERM_KEY_NONE;
    }
}
}  // namespace
std::uint32_t cell_foreground(const Cell& cell, const Palette& palette) {
    return resolve_color(cell.foreground, cell.foreground_index, cell.foreground_default, palette);
}
std::uint32_t cell_background(const Cell& cell, const Palette& palette) {
    return resolve_color(cell.background, cell.background_index, cell.background_default, palette);
}
std::string cell_text(const Cell& cell) {
    std::string text;
    for (const char32_t cp : cell.chars) {
        if (cp == 0 || cp == static_cast<char32_t>(-1)) break;
        utf8::append(text, cp);
    }
    return text;
}
std::string selected_text(const Frame& frame, Position anchor, Position head) {
    if (head < anchor) std::swap(anchor, head);
    std::string result;
    const auto last = frame.first_line + frame.lines.size();
    for (auto line = std::max(anchor.line, frame.first_line); line <= head.line && line < last;
         ++line) {
        const auto& cells = *frame.lines[static_cast<std::size_t>(line - frame.first_line)];
        const int start = line == anchor.line ? std::max(0, anchor.column) : 0;
        const int end = line == head.line
                            ? std::clamp(head.column, 0, static_cast<int>(cells.size()))
                            : static_cast<int>(cells.size());
        std::string text;
        for (int column = start; column < end; ++column) {
            const auto& cell = cells[static_cast<std::size_t>(column)];
            if (cell.width == 0) continue;
            const auto bytes = cell_text(cell);
            text += bytes.empty() ? " " : bytes;
        }
        while (!text.empty() && text.back() == ' ') text.pop_back();
        if (result.size() + text.size() > (std::size_t{4} << 20U)) break;
        result += text;
        if (line < head.line && line + 1 < last) result.push_back('\n');
    }
    return result;
}
struct Model::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    VTerm* terminal = nullptr;
    VTermScreen* screen = nullptr;
    std::size_t limit = 2000;
    std::size_t history_cells = 0;
    std::uint64_t first_line = 0;
    std::uint64_t revision = 1;
    std::deque<std::shared_ptr<const Row>> history;
    std::vector<std::shared_ptr<const Row>> visible;
    bool dirty = true;
    bool alternate = false;
    bool cursor_visible = true;
    std::string title;
    std::string output;
    ~Impl() {
        if (terminal) vterm_free(terminal);
    }
    Cell convert(const VTermScreenCell& input) const {
        Cell cell;
        std::ranges::copy(input.chars, cell.chars.begin());
        cell.width = input.chars[0] == UINT32_MAX
                         ? 0
                         : static_cast<std::uint8_t>(std::max(0, static_cast<int>(input.width)));
        cell.foreground = rgb(screen, input.fg);
        cell.background = rgb(screen, input.bg);
        cell.foreground_default = default_color(input.fg);
        cell.background_default = default_color(input.bg);
        if (VTERM_COLOR_IS_INDEXED(&input.fg)) cell.foreground_index = input.fg.indexed.idx;
        if (VTERM_COLOR_IS_INDEXED(&input.bg)) cell.background_index = input.bg.indexed.idx;
        cell.attributes = static_cast<std::uint8_t>(
            (input.attrs.bold ? 1U : 0U) | (input.attrs.underline ? 2U : 0U) |
            (input.attrs.italic ? 4U : 0U) | (input.attrs.reverse ? 8U : 0U) |
            (input.attrs.strike ? 16U : 0U));
        if (input.attrs.conceal) cell.chars = {};
        return cell;
    }
    static int damage(VTermRect rectangle, void* data) {
        auto& self = *static_cast<Impl*>(data);
        self.dirty = true;
        for (int row = std::max(0, rectangle.start_row);
             row < rectangle.end_row && std::cmp_less(row, self.visible.size()); ++row)
            self.visible[static_cast<std::size_t>(row)].reset();
        return 1;
    }
    static int cursor(VTermPos /*unused*/, VTermPos /*unused*/, int visible, void* data) {
        auto& self = *static_cast<Impl*>(data);
        self.dirty = true;
        self.cursor_visible = visible != 0;
        return 1;
    }
    static int property(VTermProp property, VTermValue* value, void* data) {
        auto& self = *static_cast<Impl*>(data);
        self.dirty = true;
        if (property == VTERM_PROP_ALTSCREEN) self.alternate = value->boolean != 0;
        if (property == VTERM_PROP_CURSORVISIBLE) self.cursor_visible = value->boolean != 0;
        if (property == VTERM_PROP_TITLE) {
            if (value->string.initial) self.title.clear();
            for (std::size_t i = 0; i < value->string.len && self.title.size() < 512; ++i) {
                const auto byte = static_cast<unsigned char>(value->string.str[i]);
                if (byte >= 32 && byte != 127) self.title.push_back(static_cast<char>(byte));
            }
            if (value->string.final && !utf8::is_valid(self.title)) self.title.clear();
        }
        return 1;
    }
    static int pushline(int columns, const VTermScreenCell* cells, void* data) {
        auto& self = *static_cast<Impl*>(data);
        if (self.limit == 0 || self.alternate) return 1;
        auto row = std::make_shared<Row>();
        row->reserve(static_cast<std::size_t>(columns));
        for (int i = 0; i < columns; ++i) row->push_back(self.convert(cells[i]));
        self.history_cells += row->size();
        self.history.push_back(std::move(row));
        while (self.history.size() > self.limit || self.history_cells > 2000000) {
            self.history_cells -= self.history.front()->size();
            self.history.pop_front();
            ++self.first_line;
        }
        self.dirty = true;
        return 1;
    }
    static int popline(int columns, VTermScreenCell* cells, void* data) {
        auto& self = *static_cast<Impl*>(data);
        if (self.history.empty()) return 0;
        const auto row = self.history.back();
        self.history.pop_back();
        self.history_cells -= row->size();
        for (int column = 0; column < columns; ++column) {
            auto& destination = cells[column];
            destination = {};
            destination.width = 1;
            vterm_state_get_default_colors(vterm_obtain_state(self.terminal), &destination.fg,
                                           &destination.bg);
            if (static_cast<std::size_t>(column) >= row->size()) continue;
            const auto& cell = (*row)[static_cast<std::size_t>(column)];
            std::ranges::copy(cell.chars, destination.chars);
            destination.width = static_cast<char>(cell.width);
            if (column + destination.width > columns) {
                destination.width = 1;
                destination.chars[0] = 0;
            }
            destination.attrs.bold = (cell.attributes & 1U) != 0;
            destination.attrs.underline = (cell.attributes & 2U) != 0;
            destination.attrs.italic = (cell.attributes & 4U) != 0;
            destination.attrs.reverse = (cell.attributes & 8U) != 0;
            destination.attrs.strike = (cell.attributes & 16U) != 0;
            destination.fg = restore_color(cell.foreground, cell.foreground_index, cell.foreground_default);
            destination.bg = restore_color(cell.background, cell.background_index, cell.background_default);
        }
        self.dirty = true;
        return 1;
    }
    static int clear(void* data) {
        auto& self = *static_cast<Impl*>(data);
        self.first_line += self.history.size();
        self.history.clear();
        self.history_cells = 0;
        self.dirty = true;
        return 1;
    }
};
Model::Model(int rows, int columns, std::size_t scrollback) : impl_(std::make_unique<Impl>()) {
    impl_->limit = std::min<std::size_t>(scrollback, 10000);
    impl_->terminal = vterm_new(std::clamp(rows, 1, kMaxRows), std::clamp(columns, 1, kMaxColumns));
    if (!impl_->terminal) throw std::bad_alloc();
    vterm_set_utf8(impl_->terminal, 1);
    impl_->screen = vterm_obtain_screen(impl_->terminal);
    set_palette(Palette{});
    vterm_screen_enable_altscreen(impl_->screen, 1);
    // Никаких OSC 52 / selection callbacks: терминал не меняет системный clipboard.
    static const VTermScreenCallbacks callbacks{
        .damage = Impl::damage,
        .moverect = nullptr,
        .movecursor = Impl::cursor,
        .settermprop = Impl::property,
        .bell = nullptr,
        .resize = nullptr,
        .sb_pushline = Impl::pushline,
        .sb_popline = Impl::popline,
        .sb_clear = Impl::clear,
    };
    vterm_screen_set_callbacks(impl_->screen, &callbacks, impl_.get());
    vterm_screen_set_damage_merge(impl_->screen, VTERM_DAMAGE_ROW);
    vterm_output_set_callback(
        impl_->terminal,
        [](const char* bytes, std::size_t size, void* data) {
            auto& output = static_cast<Impl*>(data)->output;
            if (output.size() + size <= (std::size_t{16} << 20U)) output.append(bytes, size);
        },
        impl_.get());
    vterm_screen_reset(impl_->screen, 1);
}
Model::~Model() = default;
void Model::set_palette(const Palette& palette) {
    auto* state = vterm_obtain_state(impl_->terminal);
    const auto foreground = restore_color(palette.foreground, 256, 0);
    const auto background = restore_color(palette.background, 256, 0);
    vterm_state_set_default_colors(state, &foreground, &background);
    for (std::size_t i = 0; i < palette.ansi.size(); ++i) {
        const auto color = restore_color(palette.ansi[i], 256, 0);
        vterm_state_set_palette_color(state, static_cast<int>(i), &color);
    }
    for (auto& row : impl_->visible) row.reset();
    impl_->dirty = true;
}
void Model::feed(std::string_view bytes) {
    while (!bytes.empty()) {
        const std::size_t count = vterm_input_write(impl_->terminal, bytes.data(), bytes.size());
        if (count == 0) break;
        bytes.remove_prefix(count);
    }
    vterm_screen_flush_damage(impl_->screen);
}
void Model::resize(int rows, int columns) {
    vterm_set_size(impl_->terminal, std::clamp(rows, 1, kMaxRows),
                   std::clamp(columns, 1, kMaxColumns));
    impl_->visible.clear();
    impl_->dirty = true;
    vterm_screen_flush_damage(impl_->screen);
}
void Model::key(const Input& input) {
    const auto modifiers = static_cast<VTermModifier>(input.modifiers & 7U);
    if (input.key == Key::Char)
        vterm_keyboard_unichar(impl_->terminal, static_cast<std::uint32_t>(input.character),
                               modifiers);
    else
        vterm_keyboard_key(impl_->terminal, vterm_key(input.key), modifiers);
}
void Model::text(std::string_view text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto decoded = utf8::decode(text, i);
        i += decoded.len;
        vterm_keyboard_unichar(impl_->terminal, static_cast<std::uint32_t>(decoded.cp),
                               VTERM_MOD_NONE);
    }
}
void Model::paste(std::string_view text) {
    if (text.size() > (std::size_t{4} << 20U)) return;
    vterm_keyboard_start_paste(impl_->terminal);
    for (std::size_t i = 0; i < text.size();) {
        const auto decoded = utf8::decode(text, i);
        i += decoded.len;
        if (decoded.cp == U'\r' && i < text.size() && text[i] == '\n') ++i;
        if (decoded.cp == U'\r' || decoded.cp == U'\n')
            impl_->output.push_back('\r');
        else if (decoded.cp == U'\t' || (decoded.cp >= 32 && decoded.cp != 127))
            utf8::append(impl_->output, decoded.cp);
    }
    vterm_keyboard_end_paste(impl_->terminal);
}
void Model::clear_history() {
    Impl::clear(impl_.get());
}
std::string Model::take_output() {
    return std::exchange(impl_->output, {});
}
std::shared_ptr<const Frame> Model::frame() {
    auto frame = std::make_shared<Frame>();
    vterm_get_size(impl_->terminal, &frame->rows, &frame->columns);
    VTermPos cursor{};
    vterm_state_get_cursorpos(vterm_obtain_state(impl_->terminal), &cursor);
    frame->cursor_row = cursor.row;
    frame->cursor_column = cursor.col;
    frame->cursor_visible = impl_->cursor_visible;
    frame->alternate = impl_->alternate;
    frame->title = impl_->title;
    frame->first_line = impl_->first_line;
    if (!impl_->alternate) frame->lines.assign(impl_->history.begin(), impl_->history.end());
    impl_->visible.resize(static_cast<std::size_t>(frame->rows));
    for (int row = 0; row < frame->rows; ++row) {
        auto& cached = impl_->visible[static_cast<std::size_t>(row)];
        if (!cached) {
            auto cells = std::make_shared<Row>();
            cells->reserve(static_cast<std::size_t>(frame->columns));
            for (int column = 0; column < frame->columns; ++column) {
                VTermScreenCell cell{};
                vterm_screen_get_cell(impl_->screen, {row, column}, &cell);
                cells->push_back(impl_->convert(cell));
            }
            cached = std::move(cells);
        }
        frame->lines.push_back(cached);
    }
    if (impl_->dirty) {
        ++impl_->revision;
        impl_->dirty = false;
    }
    frame->revision = impl_->revision;
    return frame;
}
}  // namespace b3ed::terminal
