// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Категории пользовательских настроек: переключатели, варианты и проверяемое поле
// значения. Сохранением владеет приложение; схема остаётся источником ограничений.

#include <span>

#include "config/settings.hpp"
#include "ui/editor_widget.hpp"

namespace b3ed::ui {

struct SettingsCategory {
    std::string_view id;
    std::string_view title;
};
std::span<const SettingsCategory> settings_categories() noexcept;
Result<json::Value> parse_setting_input(const config::SettingSpec& spec, std::string_view text);

class SettingsDialog final : public Widget {
public:
    SettingsDialog(const config::Settings& settings, FontMeasurer& measurer,
                   render::GlyphCache& glyphs, Clipboard& clipboard);
    void open(std::string_view category = {});
    void close();
    void place(const render::Rect& window);
    void move_selection(int direction);
    void move_category(int direction);
    void accept();
    void use_default();
    void refresh();
    void dispatch_pending();  // мышь откладывает замену редактора поля до after_events
    bool has_draft() const;
    std::function<Status(std::string_view, const json::Value&)> on_save;
    std::function<void()> on_close;

    void layout() override;
    void paint(PaintContext& context) override;
    bool on_mouse_down(const platform::MouseButtonEvent& event) override;
    bool on_wheel(const platform::WheelEvent& event) override;
    bool on_text(std::string_view text) override;
    bool focusable() const override { return true; }
    std::uint64_t content_revision() const override { return revision_; }

private:
    const config::SettingSpec* selected() const;
    void select_category(std::size_t index);
    void select(std::size_t index);
    void load_input();
    void focus_value();
    bool save(const json::Value& value);
    bool apply_draft();
    void ensure_visible();
    float row_height() const;
    render::Rect list_rect() const;
    render::Rect row_rect(std::size_t index) const;
    render::Rect category_rect(std::size_t index) const;
    render::Rect button_rect(int index) const;
    void draw_text(PaintContext& context, std::string_view text, const render::Rect& rect,
                   render::Color color) const;
    void paint_rows(PaintContext& context);
    void paint_details(PaintContext& context);

    const config::Settings* settings_;
    FontMeasurer* measurer_;
    render::GlyphCache* glyphs_;
    Clipboard* clipboard_;
    std::shared_ptr<Document> input_doc_;
    EditorWidget* input_;
    std::vector<const config::SettingSpec*> items_;
    std::size_t category_ = 0;
    std::size_t selected_ = 0;
    std::size_t scroll_ = 0;
    std::string original_input_;
    std::string message_;
    bool error_ = false;
    std::function<void()> pending_;
    std::uint64_t revision_ = 0;
};

}  // namespace b3ed::ui
