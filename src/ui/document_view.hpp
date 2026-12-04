// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Нативное представление с таблицами, выделением, клавиатурой и привязкой прокрутки к блоку.
#include <map>

#include "plugins/document_view.hpp"
#include "ui/font_measurer.hpp"
#include "ui/widget.hpp"
namespace b3ed::ui {
class Clipboard;
class DocumentView final : public Widget {
public:
    enum class Action : std::uint8_t {
        Previous,
        Next,
        Activate,
        FocusNext,
        PageUp,
        PageDown,
        Start,
        End,
        Copy,
        SelectAll,
    };
    DocumentView(const plugins::DocumentViewSpec& spec, FontMeasurer& measurer,
                 Clipboard* clipboard = nullptr);
    void set_document(const plugins::DocumentViewSpec& spec, bool reset_scroll);
    void perform(Action action);
    bool has_navigation() const noexcept { return !spec_.navigation.empty(); }
    bool navigation_visible() const noexcept { return navigation_width_ > 0; }
    void toggle_navigation();
    bool focusable() const override { return true; }
    void layout() override;
    void paint(PaintContext& context) override;
    bool on_mouse_down(const platform::MouseButtonEvent& event) override;
    void on_mouse_drag(const platform::MouseMoveEvent& event) override;
    void on_mouse_up(const platform::MouseButtonEvent& event) override;
    void on_mouse_cancel() override { pressed_block_.reset(); }
    bool on_wheel(const platform::WheelEvent& event) override;
    std::function<void(plugins::SourceRange)> on_navigate;
    std::uint64_t content_revision() const override { return revision_; }

private:
    struct Part {
        std::string text;
        std::vector<std::pair<std::size_t, plugins::SpanStyle>> styles;
        std::size_t offset = 0;
        float x = 0;
        float width = 0;
    };
    struct Row {
        std::vector<Part> parts;
        std::size_t block = 0;
        float y = 0;
        float height = 0;
        float indent = 0;
        float scale = 1;
    };
    struct NavRow {
        std::string text;
        std::optional<std::size_t> item;
    };
    struct Anchor {
        std::string text;
        std::size_t source = 0;
        float delta = 0;
    };
    std::optional<Anchor> anchor() const;
    void restore_anchor(const std::optional<Anchor>& saved);
    std::vector<Part> wrap(const std::vector<plugins::DocumentSpan>& spans, float width,
                           std::size_t offset, float x);
    void rebuild();
    void clamp_scroll();
    void navigate(std::size_t index);
    const render::Font* scaled_font(const render::Font& font, float scale);
    std::size_t hit(float x, float y) const;
    FontMeasurer* measurer_;
    Clipboard* clipboard_;
    plugins::DocumentViewSpec spec_;
    std::vector<Row> rows_;
    std::vector<NavRow> navigation_;
    std::string copy_text_;
    std::size_t anchor_ = 0;
    std::size_t head_ = 0;
    std::optional<std::size_t> pressed_block_;
    std::size_t selected_navigation_ = 0;
    bool navigation_focus_ = true;
    float navigation_width_ = 0;
    std::optional<bool> navigation_expanded_;
    std::map<std::pair<std::uint32_t, int>, render::Font> scaled_fonts_;
    float content_height_ = 0;
    float scroll_ = 0;
    float navigation_scroll_ = 0;
    float layout_width_ = -1;
    std::uint64_t font_revision_ = 0;
    std::uint64_t revision_ = 0;
};
}  // namespace b3ed::ui
