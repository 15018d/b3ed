// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Логика виджета редактора: курсоры, команды, прокрутка, мышь, буфер обмена, IME.
//
// Не зависит от GPU и шрифтов: геометрию текста даёт TextMeasurer, а буфер обмена —
// интерфейс Clipboard. Поэтому всё поведение редактора проверяется юнит-тестами.
//
// Координаты: (x, y) в пикселях относительно левого верхнего угла области текста
// (без гуттера), без учёта прокрутки — как их видит пользователь. Прокрутка
// (scroll_x/scroll_y) — смещение содержимого.
//
// Вертикальная геометрия вычисляется только в line_top()/line_at_y(): когда появится
// мягкий перенос строк, менять придётся их, а не всю логику.

#include <cstdint>
#include <functional>
#include <utility>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/document.hpp"
#include "core/text_decoration.hpp"
#include "core/indent.hpp"
#include "core/syntax_indent.hpp"
#include "core/xml_edit.hpp"
#include "core/comment_style.hpp"
#include "core/snippet_session.hpp"
#include "core/selection.hpp"
#include "core/signal.hpp"
#include "platform/window/window.hpp"
#include "ui/editor_commands.hpp"
#include "ui/text_layout.hpp"
#include "ui/wrap_map.hpp"

namespace b3ed::ui {

class Clipboard {
public:
    Clipboard() = default;
    Clipboard(const Clipboard&) = delete;
    Clipboard& operator=(const Clipboard&) = delete;
    Clipboard(Clipboard&&) = delete;
    Clipboard& operator=(Clipboard&&) = delete;
    virtual ~Clipboard() = default;

    virtual std::string text() = 0;
    virtual void set_text(std::string_view text) = 0;
    // «Первичное выделение» X11/Wayland (вставка средней кнопкой); где его нет — пусто.
    virtual std::string primary_text() { return {}; }
    virtual void set_primary_text(std::string_view /*text*/) {}
};

// Буфер обмена в памяти (тесты, headless).
class MemoryClipboard final : public Clipboard {
public:
    std::string text() override { return text_; }
    void set_text(std::string_view text) override { text_ = text; }

private:
    std::string text_;
};

enum class WhitespaceMode { None, Selection, All };

struct EditorOptions {
    IndentStyle indent = {};        // отступ (обычно — detect_indentation по файлу)
    bool auto_indent = true;        // Enter повторяет отступ текущей строки
    bool smart_backspace = true;    // Backspace в отступе — до предыдущей позиции
    float scroll_margin_lines = 3;  // сколько строк держать между курсором и краем при прокрутке
    bool scroll_beyond_last_line = true;
    bool word_wrap = false;  // мягкий перенос по ширине области текста
    WhitespaceMode draw_white_space = WhitespaceMode::None;
    // Встроенные поля ввода используют буквальный ввод; виды документов включают
    // эти опции из пользовательских/языковых настроек.
    bool auto_match_enabled = false;
    bool indent_brackets = false;
    bool smart_indent = true;
    IndentSyntax indent_syntax = IndentSyntax::None;
    // NOLINTNEXTLINE(readability-redundant-member-init): совместимость агрегатных вызовов
    std::string line_comment = {};  // маркер из данных языка, независимо от подсветки
    // NOLINTNEXTLINE(readability-redundant-member-init): агрегаты в GCC
    BlockComment block_comment = {};
    friend bool operator==(const EditorOptions&, const EditorOptions&) = default;
};

class EditorController {
public:
    EditorController(std::shared_ptr<Document> doc, TextMeasurer& measurer, Clipboard& clipboard,
                     EditorOptions options = {});

    EditorController(const EditorController&) = delete;
    EditorController& operator=(const EditorController&) = delete;
    EditorController(EditorController&&) = delete;
    EditorController& operator=(EditorController&&) = delete;
    ~EditorController() = default;

    // ---- состояние
    const Document& document() const noexcept { return *doc_; }
    const std::shared_ptr<Document>& document_ptr() const noexcept { return doc_; }
    const SelectionSet& selections() const noexcept { return sels_; }
    // Подсветка диапазонов (совпадения поиска и т. п.): по возрастанию, не перекрываются.
    // Правки переносят их (задетые правкой — исчезают), как курсоры других видов.
    void set_highlights(std::vector<TextRange> ranges);
    const std::vector<TextRange>& highlights() const noexcept { return highlights_; }
    // Волнистые подчёркивания (диагностика языкового сервера): правки сдвигают их, правка
    // внутри — растягивает или сжимает (подчёркивание не пропадает от набора в нём).
    struct Underline {
        TextRange range;
        std::uint8_t kind = 0;  // 0 — ошибка, 1 — предупреждение, 2 — сведения, 3 — подсказка
        std::size_t tag = 0;    // номер у владельца (сообщение диагностики)
        friend bool operator==(const Underline&, const Underline&) = default;
    };
    void set_underlines(std::vector<Underline> underlines);
    const std::vector<Underline>& underlines() const noexcept { return underlines_; }
    // Независимый слой плагинов; снимок общий для всех видов документа.
    // Любая правка снимает оформление, рассчитанное для прежней версии.
    void set_decorations(std::shared_ptr<const std::vector<TextDecoration>> decorations);
    std::span<const TextDecoration> decorations() const noexcept {
        return decorations_ ? std::span<const TextDecoration>(*decorations_) : std::span<const TextDecoration>{};
    }
    void set_selections(SelectionSet sels);
    const EditorOptions& options() const noexcept { return options_; }
    void set_options(const EditorOptions& options);
    // Сменился шрифт/измеритель: пересчитать перенос и пределы прокрутки.
    void invalidate_layout();
    TextMeasurer& measurer() noexcept { return *measurer_; }
    Clipboard& clipboard() noexcept { return *clipboard_; }
    // Растёт при любом видимом изменении (текст, курсоры, прокрутка, IME) — сигнал перерисовки.
    std::uint64_t revision() const noexcept { return revision_; }

    // ---- команды и ввод
    // Выполнить команду. Возвращает true, если команда что-то изменила или была применима.
    bool execute(EditorCommand cmd);
    // Набранный текст (клавиатура, завершённая композиция IME).
    void type(std::string_view text);
    // Буквальная вставка командой/из первичного выделения, одним шагом Undo.
    void insert(std::string_view text);
    Status insert_snippet(std::string_view source);
    Result<ExpandedSnippet> prepare_snippet(std::string_view source, const Selection& selection,
                                            std::size_t cursor_index = 0) const;
    void begin_snippet(std::vector<PlacedSnippet> snippets, std::size_t primary = 0);
    bool snippet_active() const noexcept { return !doc_->read_only() && snippet_.valid_for(sels_); }
    bool snippet_choices() const noexcept { return snippet_active() && snippet_.has_choices(); }
    void set_snippet_variables(std::function<SnippetVariables()> provider) { snippet_variables_ = std::move(provider); }
    // Незавершённая композиция IME: показывается у курсора, в документ не попадает.
    void set_preedit(std::string text, int cursor);
    const std::string& preedit() const noexcept { return preedit_; }
    int preedit_cursor() const noexcept { return preedit_cursor_; }
    // Ошибка последней операции (например, правка не применилась) — для статус-бара.
    const std::string& last_error() const noexcept { return last_error_; }

    // ---- мышь
    // Модификаторы: Shift — расширить основное выделение, Ctrl — добавить курсор,
    // Alt+Shift — колоночное (прямоугольное) выделение.
    void mouse_down(float x, float y, int clicks, platform::Modifiers mods);
    void mouse_drag(float x, float y);
    void mouse_up();
    bool dragging() const noexcept { return drag_.has_value(); }
    // Протягивание за краем области текста: прокрутить на dt секунд (скорость растёт
    // с расстоянием от края) и продолжить выделение. Возвращает true, пока точка
    // за краем — вызывающий продолжает тикать таймером.
    bool drag_autoscroll(float x, float y, float dt_seconds);

    // ---- геометрия и прокрутка
    void set_viewport(float width, float height);
    float viewport_width() const noexcept { return view_w_; }
    float viewport_height() const noexcept { return view_h_; }
    float scroll_x() const noexcept { return scroll_x_; }
    float scroll_y() const noexcept { return scroll_y_; }
    void scroll_by(float dx, float dy);
    void scroll_to(float x, float y);
    // Прокрутить так, чтобы основной курсор был виден. margin_lines — поле сверху/снизу
    // (по умолчанию — из опций; 0 — только не дать курсору уйти за край).
    void reveal_primary(std::optional<float> margin_lines = std::nullopt);

    float line_top(std::size_t line) const;   // y верхнего края строки в координатах документа
    std::size_t line_at_y(float doc_y) const;  // строка под y (в координатах документа)
    std::pair<std::size_t, std::size_t> visible_lines() const;  // [first, last]
    // Мягкий перенос: разбиение строки на ряды и номер первого ряда строки.
    const LineWrap& line_wrap(std::size_t line);
    std::size_t first_row(std::size_t line) const;
    bool word_wrap_active() const noexcept { return wrap_.enabled(); }
    // Прямоугольник каретки основного курсора в координатах области текста (для IME).
    struct CaretRect {
        float x, y, w, h;
    };
    CaretRect primary_caret_rect();
    // Позиция в тексте под точкой (координаты области текста).
    std::size_t offset_at(float x, float y);

private:
    // Вложенные операции сохраняют внешний флаг: свои курсоры не переносятся дважды.
    class ScopedFlag {
    public:
        explicit ScopedFlag(bool& flag) : flag_(&flag), previous_(std::exchange(flag, true)) {}
        ScopedFlag(const ScopedFlag&) = delete;
        ScopedFlag& operator=(const ScopedFlag&) = delete;
        ScopedFlag(ScopedFlag&&) = delete;
        ScopedFlag& operator=(ScopedFlag&&) = delete;
        ~ScopedFlag() { *flag_ = previous_; }
    private:
        bool* flag_;
        bool previous_;
    };
    void map_highlights(std::span<const TextChange> changes);
    enum class DragMode { Char, Word, Line, Column };
    struct Drag {
        DragMode mode;
        TextRange anchor;  // исходное слово/строка (для Word/Line) или каретка (Char)
        bool add;          // выделение добавляется к существующим (Ctrl+клик)
        SelectionSet base; // выделения до начала протягивания (для add)
        // Column: угол прямоугольника — визуальный ряд и x в координатах документа.
        std::size_t column_row = 0;
        float column_x = 0;
    };
    // Прямоугольник между (row_a, x_a) и (row_b, x_b): по выделению на каждый визуальный
    // ряд; основное — в ряду row_b (где мышь).
    SelectionSet column_selection(std::size_t row_a, float x_a, std::size_t row_b, float x_b,
                                  bool include_end = false);
    void extend_column(EditorCommand cmd);
    std::size_t row_at(float y) const;

    std::string line_text(std::size_t line) const;
    float line_x(std::size_t offset);              // x в строке (без учёта переноса)
    float visual_x(const Selection& selection);    // x внутри визуального ряда
    std::size_t visual_row(const Selection& selection);  // номер визуального ряда (глобальный)
    Selection caret_at_row(std::size_t row, float x, bool include_end = false);
    Selection row_boundary(const Selection& selection, bool end, bool extend);
    void update_wrap_width();

    void touch() noexcept;
    bool snippet_edit(SnippetEdit action, std::span<const std::string_view> texts = {});
    bool snippet_move(bool previous);
    bool snippet_choose(bool previous);
    void apply_motion(EditorCommand cmd, bool extend);
    void move_vertical(int rows, bool extend, std::optional<float> reveal_margin = std::nullopt);
    void add_cursor_vertical(int dir);
    bool commit(const Status& st);
    void after_edit();
    void align_selections();
    void drag_to(float x, float y, std::optional<float> reveal_margin);

    void newline();
    void toggle_markdown_task();
    bool type_bracket(char c);
    bool type_xml_greater();
    bool toggle_comment();
    void insert_literal(std::string_view text, UndoGroup group);
    bool single_selection_on_line(std::size_t index) const;
    void indent();
    void outdent();
    void delete_lines();
    void duplicate_lines();
    void copy(bool cut);
    void paste();
    // Номера строк, затронутых выделениями (каждая — один раз, по возрастанию).
    std::vector<std::size_t> touched_lines() const;

    std::shared_ptr<Document> doc_;
    TextMeasurer* measurer_;
    Clipboard* clipboard_;
    EditorOptions options_;
    SyntaxIndent syntax_indent_;
    XmlEdit xml_edit_;
    SnippetSession snippet_;
    std::function<SnippetVariables()> snippet_variables_;
    WrapMap wrap_;
    SelectionSet sels_;
    std::vector<TextRange> highlights_;
    std::vector<Underline> underlines_;
    std::shared_ptr<const std::vector<TextDecoration>> decorations_;

    float view_w_ = 0;
    float view_h_ = 0;
    float scroll_x_ = 0;
    float scroll_y_ = 0;

    std::string preedit_;
    int preedit_cursor_ = 0;
    std::optional<Drag> drag_;
    // Позиции углов привязаны к тексту: уточнение числа рядов выше них не сдвигает рамку.
    // Желаемый x сохраняется и за концом короткого ряда.
    struct KeyboardColumn {
        Selection anchor;
        Selection head;
        float anchor_x;
        float head_x;
    };
    std::optional<KeyboardColumn> keyboard_column_;
    std::string last_error_;
    std::uint64_t revision_ = 1;
    bool own_edit_ = false;               // идёт наша правка (не переносить курсоры повторно)
    bool occurrence_whole_word_ = false;  // Ctrl+D начат со слова под курсором — искать целые слова
    Connection doc_changed_;              // последним: отписывается первым при разрушении

    // Что было скопировано последним: если вставляется тот же текст, можно вставить его
    // по частям на курсоры (мультикурсорное копирование) или целой строкой (копирование
    // пустого выделения копирует строку — как в Sublime/VS Code).
    struct CopyInfo {
        std::string text;
        std::vector<std::string> parts;
        bool whole_lines = false;
    };
    CopyInfo last_copy_;
};

}  // namespace b3ed::ui
