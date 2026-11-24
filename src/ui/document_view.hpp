// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Нативный предпросмотр: перенос по графемам, стили, независимая навигация по источнику.
#include "ui/widget.hpp"
#include "ui/font_measurer.hpp"
#include "plugins/document_view.hpp"
namespace b3ed::ui {
class DocumentView final : public Widget {
public:
    DocumentView(const plugins::DocumentViewSpec& spec, FontMeasurer& measurer);
    void set_document(const plugins::DocumentViewSpec& spec, bool reset_scroll);
    bool focusable() const override { return true; }
    void layout() override;
    void paint(PaintContext& context) override;
    bool on_mouse_down(const platform::MouseButtonEvent& event) override;
    bool on_wheel(const platform::WheelEvent& event) override;
    std::function<void(plugins::SourceRange)> on_navigate;
    std::uint64_t content_revision() const override { return revision_; }
private:
    struct Row {
        std::string text;
        std::vector<std::pair<std::size_t, plugins::SpanStyle>> styles;
        std::size_t block = 0;
        float y = 0;
        float height = 0;
        float indent = 0;
        float scale = 1;
    };
    struct NavRow { std::string text; std::optional<std::size_t> item; };
    void rebuild();
    void clamp_scroll();
    FontMeasurer* measurer_;
    plugins::DocumentViewSpec spec_;
    std::vector<Row> rows_;
    std::vector<NavRow> navigation_;
    float navigation_width_ = 0;
    float content_height_ = 0;
    float scroll_ = 0;
    float navigation_scroll_ = 0;
    float layout_width_ = -1;
    float layout_line_height_ = 0;
    std::uint64_t revision_ = 0;
};
}
