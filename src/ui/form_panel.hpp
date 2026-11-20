// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Ограниченная нативная форма: редакторы полей, кнопки, обход фокуса и состояние работы.
#include "ui/editor_widget.hpp"
#include "plugins/panels.hpp"
namespace b3ed::ui {
class FormPanel final : public Widget {
public:
    FormPanel(const plugins::FormSpec& spec, FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard);
    std::vector<std::string> values() const;
    void set_state(bool busy, std::string message, bool error);
    void move_focus(int direction);
    void accept();
    Widget* first_focus() const;
    float preferred_height() const;
    std::function<void(std::size_t)> on_action;
    void layout() override;
    void paint(PaintContext& context) override;
    std::uint64_t content_revision() const override { return revision_; }
    bool focusable() const override { return true; }
private:
    class Button;
    float row_height() const;
    plugins::FormSpec spec_;
    FontMeasurer* measurer_;
    std::vector<EditorWidget*> fields_;
    std::vector<std::shared_ptr<Document>> documents_;
    std::vector<Button*> buttons_;
    bool busy_ = false;
    std::string message_;
    bool error_ = false;
    std::uint64_t revision_ = 0;
};
}  // namespace b3ed::ui
