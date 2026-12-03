// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Быстрая панель: поле ввода + список с нечётким поиском, поверх окна (оверлей).
// Одна на всё: палитра команд, встроенные диалоги «Открыть»/«Сохранить как», позже —
// Ctrl+P (файлы проекта), переход к символу, выбор кодировки, плагины.
//
// Что показывать и что делать при выборе — описывает QuickPanelSpec (данные + колбэки).
// Навигация — команды overlay.* в кеймапе (перепривязываемые), поле ввода — обычный
// EditorWidget со всеми командами редактора.

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/fuzzy.hpp"
#include "core/signal.hpp"
#include "ui/editor_widget.hpp"
#include "ui/widget.hpp"

namespace b3ed::ui {

// NOLINTBEGIN(readability-redundant-member-init): явные «= {}» нужны GCC для designated init
struct QuickItem {
    std::string id;            // команда, путь — что угодно для on_accept
    std::string label;         // основной текст (по нему — подсветка совпадений)
    std::string detail = {};   // приглушённый текст после label (каталог, описание)
    std::string hint = {};     // справа (сочетание клавиш, «folder»)
    FuzzyMatch match = {};     // позиции совпавших символов label
    bool disabled = false;  // виден, но принятие решает владелец (с объяснением причины)
};

// Отфильтровать и упорядочить элементы по запросу (по label). Пустой запрос — порядок
// не меняется; иначе — по убыванию оценки, при равенстве — исходный порядок.
void fuzzy_filter(std::vector<QuickItem>& items, std::string_view query);
// Ограничивает объём DP для данных плагинов; тяжёлые запросы — линейная подпоследовательность.
void bounded_fuzzy_filter(std::vector<QuickItem>& items, std::string_view query);

enum class QuickAccept : std::uint8_t { kClose, kKeepOpen };

struct DropdownPlacement {
    render::Rect bounds;
    std::size_t rows = 1;
};
// Список открывается у поля вверх или вниз и целиком остаётся в доступной области.
DropdownPlacement dropdown_placement(const render::Rect& anchor, const render::Rect& viewport,
                                     float row_height, float header_height, std::size_t rows,
                                     float minimum_width);

struct QuickPanelSpec {
    std::string name;                // для контекста overlay_name: "command_palette", "open_file"...
    std::string placeholder = {};    // подсказка в пустом поле
    std::string initial_text = {};   // начальный текст (каретка — в конце)
    std::string empty_text = "No matches";
    // Элементы для запроса (уже отфильтрованные и упорядоченные).
    std::function<std::vector<QuickItem>(std::string_view query)> items;
    // Фоновый источник: poll сообщает об обновлении, empty_message — о чтении/ошибке.
    std::function<bool()> poll = {};
    std::function<std::string()> empty_message = {};
    // Enter: выбранный элемент (nullptr — список пуст) и текст запроса.
    std::function<QuickAccept(const QuickItem* item, std::string_view query)> on_accept;
    // Tab: новый текст поля (дополнение пути и т. п.); nullopt — ничего не делать.
    std::function<std::optional<std::string>(const QuickItem& item, std::string_view query)> on_complete = {};
};
// NOLINTEND(readability-redundant-member-init)

class QuickPanel final : public Widget {
public:
    QuickPanel(FontMeasurer& measurer, render::GlyphCache& glyphs, Clipboard& clipboard);

    void open(QuickPanelSpec spec);
    void close();
    bool is_open() const noexcept { return open_; }
    const std::string& name() const noexcept { return spec_.name; }

    std::string query() const;
    void set_query(std::string_view text);  // заменить текст поля, каретка — в конец
    // Обновить список с тем же запросом и выбором, если пункт с тем же id и текстом остался.
    void refresh();
    void poll();
    void set_empty_text(std::string text);  // «Indexing files...» → «No matching files»
    void set_message(std::string text, bool error);  // строка под полем ввода (ошибка, подсказка)

    // Разместить панель в окне (сверху по центру).
    void place(const render::Rect& window);
    void place_dropdown(const render::Rect& anchor, const render::Rect& viewport);
    void select_item(std::string_view id);

    // ---- навигация (команды overlay.*)
    void move_selection(int delta);
    void move_page(int direction);
    QuickAccept accept();  // Enter
    bool complete();       // Tab: true — дополнено

    EditorWidget& input() noexcept { return *input_; }
    std::size_t item_count() const noexcept { return items_.size(); }
    std::size_t selected() const noexcept { return selected_; }
    const QuickItem& item(std::size_t i) const { return items_[i]; }

    // Щелчок по элементу: панель выбирает его и просит владельца выполнить accept()
    // (позже, вне обработки события мыши).
    std::function<void()> on_mouse_accept;

    // ---- Widget
    void layout() override;
    void paint(PaintContext& ctx) override;
    std::uint64_t content_revision() const override { return revision_; }
    bool on_mouse_down(const platform::MouseButtonEvent& e) override;
    bool on_wheel(const platform::WheelEvent& e) override;

private:
    void refilter();
    float row_height() const;
    float list_top() const;
    std::size_t visible_rows() const;
    void ensure_selected_visible();

    FontMeasurer* measurer_;
    std::shared_ptr<Document> input_doc_;
    EditorWidget* input_;  // ребёнок
    Connection input_changed_;
    QuickPanelSpec spec_;
    std::vector<QuickItem> items_;
    std::string message_;
    bool message_error_ = false;
    std::size_t selected_ = 0;
    std::size_t scroll_ = 0;  // первый видимый элемент
    struct DropdownAnchor {
        render::Rect field;
        render::Rect viewport;
    };
    std::optional<DropdownAnchor> dropdown_;
    std::size_t row_limit_ = 12;
    bool open_ = false;
    bool suppress_refilter_ = false;
    std::uint64_t revision_ = 1;
};

}  // namespace b3ed::ui
