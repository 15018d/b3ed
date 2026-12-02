// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Панель поиска внизу окна (как в Sublime):
//   [.*] [Aa] [ab]  Find:    [______________________]   3 of 17
//                   Replace: [______________________]   (режим замены)
//                   Where:   [______________________]   (поиск по файлам)
// Поля — обычные редакторы (все команды редактирования работают), переключатели —
// щелчком или Alt+R / Alt+C / Alt+W. Что делать с запросом — решает владелец (команды find.*).

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "core/find.hpp"
#include "core/signal.hpp"
#include "ui/editor_widget.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

enum class FindMode : std::uint8_t { kFind, kReplace, kFindInFiles, kReplaceInFiles };

constexpr bool project_find(FindMode mode) noexcept {
    return mode == FindMode::kFindInFiles || mode == FindMode::kReplaceInFiles;
}

class FindPanel final : public Widget {
public:
    enum class Field : std::uint8_t { kFind, kReplace, kWhere };

    FindPanel(FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard);

    void show(FindMode mode);
    FindMode mode() const noexcept { return mode_; }
    float preferred_height(float width) const;

    EditorWidget& field(Field f) noexcept { return *fields_[static_cast<std::size_t>(f)]; }
    // Каким полем является виджет (для контекста клавиш); nullopt — не поле панели.
    std::optional<Field> field_of(const Widget* w) const noexcept;
    bool field_visible(Field f) const noexcept;
    // Следующее/предыдущее видимое поле (Tab / Shift+Tab).
    Field neighbour_field(Field from, int direction) const noexcept;

    std::string text(Field f) const;
    void set_text(Field f, std::string_view text);  // и выделить его целиком

    FindQuery query() const;
    void set_query(const FindQuery& query);
    bool in_selection() const noexcept { return in_selection_; }
    void set_in_selection(bool enabled);
    void toggle_regex();
    void toggle_case();
    void toggle_whole_word();

    void set_status(std::string text, bool error);

    // Запрос изменился (текст поиска или переключатели) — поиск по мере набора.
    std::function<void()> on_query_changed;
    std::function<void()> on_toggle_selection;

    void layout() override;
    void paint(PaintContext& ctx) override;
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    std::uint64_t content_revision() const override { return revision_; }

private:
    float row_height() const;
    std::size_t rows() const;
    bool compact(float width) const;
    float label_x() const;
    bool toggle_visible(std::size_t index) const;
    render::Rect toggle_rect(std::size_t i) const;
    void changed();

    FontMeasurer* measurer_;
    std::array<std::shared_ptr<Document>, 3> docs_;
    std::array<EditorWidget*, 3> fields_{};
    Connection find_changed_;
    FindMode mode_ = FindMode::kFind;
    bool regex_ = false;
    bool case_sensitive_ = false;
    bool whole_word_ = false;
    bool in_selection_ = false;
    std::string status_;
    bool status_error_ = false;
    bool suppress_ = false;
    std::uint64_t revision_ = 1;
};

}  // namespace b3ed::ui
