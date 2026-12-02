// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Категории пользовательских настроек: переключатели, варианты и проверяемое поле
// значения. Сохранением владеет приложение; схема остаётся источником ограничений.

#include <map>
#include <span>

#include "config/settings.hpp"
#include "ui/editor_widget.hpp"
#include "ui/quick_panel.hpp"

namespace b3ed::ui {

struct SettingsCategory {
    std::string_view id;
    std::string_view title;
    std::string_view description;
};
std::span<const SettingsCategory> settings_categories() noexcept;
std::vector<const config::SettingSpec*> filter_settings(const config::Settings& settings,
                                                        std::string_view category,
                                                        std::string_view query, bool modified_only);

struct SettingsDialogLayout {
    render::Rect sidebar;
    render::Rect search;
    render::Rect modified;
    render::Rect heading;
    render::Rect list;
    render::Rect details;
    render::Rect footer;
    bool stacked = false;
    bool compact = false;
};
SettingsDialogLayout settings_dialog_layout(const render::Rect& bounds, float cell, float line);
Result<json::Value> parse_setting_input(const config::SettingSpec& spec, std::string_view text);
QuickItem setting_choice(const json::Value& value, std::string label = {});
std::vector<QuickItem> setting_choices(const config::SettingSpec& spec);

class SettingsDialog final : public Widget {
public:
    SettingsDialog(const config::Settings& settings, FontMeasurer& measurer,
                   render::GlyphCache& glyphs, Clipboard& clipboard);
    void open(std::string_view category = {}, std::string_view language = {});
    void close();
    void place(const render::Rect& window);
    void move_selection(int direction);
    void move_setting(int direction);
    void move_page(int direction);
    void move_category(int direction);
    void open_choices();
    bool cancel_choices();
    bool cancel();
    void focus_search();
    void toggle_modified();
    void refresh_choices();
    void accept();
    void use_default();
    void toggle_details();
    void open_project_source();
    std::string color_theme_preview() const;
    void refresh();
    void dispatch_pending();  // мышь откладывает замену редактора поля до after_events
    bool has_draft() const;
    std::function<Status(std::string_view, const json::Value&)> on_save;
    std::function<void()> on_close;
    std::function<void()> on_open_project_source;
    std::function<std::vector<QuickItem>(std::string_view)> on_choices;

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
    void rebuild_items(std::string_view preserve_key = {});
    void apply_filter();
    bool search_focused() const;
    void remember_values();
    void load_input();
    void focus_value();
    bool save(const json::Value& value);
    bool apply_draft();
    const std::vector<QuickItem>& choices_for(const config::SettingSpec& spec) const;
    void choose_value(const QuickItem& item, std::string_view query);
    void place_choices();
    void ensure_visible();
    float row_height() const;
    float inline_details_height() const;
    render::Rect details_toggle_rect() const;
    render::Rect inline_details_rect() const;
    std::string inline_details_text() const;
    void scroll_details(int amount);
    render::Rect effective_rect(std::size_t index) const;
    SettingsDialogLayout geometry() const;
    render::Rect list_rect() const;
    render::Rect row_rect(std::size_t index) const;
    render::Rect value_rect(std::size_t index) const;
    render::Rect category_rect(std::size_t index) const;
    render::Rect button_rect(int index) const;
    void draw_text(PaintContext& context, std::string_view text, const render::Rect& rect,
                   render::Color color) const;
    void paint_rows(PaintContext& context);
    void paint_details(PaintContext& context);
    void draw_wrapped(PaintContext& context, std::string_view text, const render::Rect& rect,
                      render::Color color, std::size_t first_row = 0) const;
    void paint_checkbox(PaintContext& context, const render::Rect& rect, bool checked,
                        std::string_view label) const;
    void paint_boolean(PaintContext& context, const render::Rect& rect, bool value,
                       bool focused) const;

    const config::Settings* settings_;
    FontMeasurer* measurer_;
    render::GlyphCache* glyphs_;
    Clipboard* clipboard_;
    std::shared_ptr<Document> input_doc_;
    EditorWidget* input_;
    std::shared_ptr<Document> search_doc_;
    EditorWidget* search_ = nullptr;
    Connection search_changed_;
    std::string query_;
    std::string language_;
    bool modified_only_ = false;
    bool filter_pending_ = false;
    bool suppress_search_ = false;
    bool search_focus_ = false;
    std::vector<json::Value> user_values_;
    std::vector<std::size_t> category_counts_;
    QuickPanel* choices_popup_ = nullptr;
    std::map<std::string, std::vector<QuickItem>, std::less<>> choice_cache_;
    bool custom_input_ = false;
    bool has_overrides_ = false;
    bool details_expanded_ = false;
    std::size_t details_scroll_ = 0;
    std::vector<const config::SettingSpec*> items_;
    std::size_t category_ = 1;
    std::size_t browsing_category_ = 1;
    std::size_t selected_ = 0;
    std::size_t scroll_ = 0;
    std::string original_input_;
    std::string message_;
    bool error_ = false;
    std::function<void()> pending_;
    std::uint64_t revision_ = 0;
};

}  // namespace b3ed::ui
