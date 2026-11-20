// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Нижняя панель: общий заголовок и текстовый вывод либо интерактивная форма.
#include "ui/editor_widget.hpp"
#include "ui/form_panel.hpp"
namespace b3ed::ui {
class OutputPanel final : public Widget {
public:
    OutputPanel(FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard);
    void set_content(std::string title, std::string text, bool reset_selection);
    void set_form(std::string title, const plugins::FormSpec& spec, bool reset);
    FormPanel* form() const noexcept { return form_; }
    Widget* focus_target() const;
    float preferred_height() const;
    void clear();
    EditorWidget* editor() const noexcept { return editor_; }
    std::function<void()> on_hide;
    std::function<void()> on_select;
    void layout() override;
    void paint(PaintContext& context) override;
    bool on_mouse_down(const platform::MouseButtonEvent& event) override;
    std::uint64_t content_revision() const override { return revision_; }
private:
    float header_height() const;
    FontMeasurer* measurer_;
    render::GlyphCache* glyphs_;
    Clipboard* clipboard_;
    EditorWidget* editor_ = nullptr;
    FormPanel* form_ = nullptr;
    std::string title_;
    std::string text_;
    std::uint64_t revision_ = 0;
};
}  // namespace b3ed::ui
