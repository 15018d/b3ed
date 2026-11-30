// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Document — текст + история правок + формат файла (кодировка, BOM, переводы строк).
//
// Document не знает о файловой системе: загрузка/сохранение — в слое workspace,
// который передаёт сюда сырые байты (from_bytes) и забирает их (serialize).
//
// Инварианты:
//  * внутри текста строки разделяются только '\n' (вставляемый текст тоже
//    нормализуется); при сериализации '\n' разворачивается в line_ending();
//  * любое изменение текста проходит через apply/undo/redo, увеличивает
//    version() и оповещает подписчиков on_change().
//
// Не потокобезопасен; для фоновых задач берите snapshot().

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/encoding.hpp"
#include "core/auto_pairs.hpp"
#include "core/history.hpp"
#include "core/line_endings.hpp"
#include "core/piece_tree.hpp"
#include "core/result.hpp"
#include "core/selection.hpp"
#include "core/signal.hpp"

namespace b3ed {

// Замена [offset, offset + length) на text. Смещения — в координатах текста
// до применения всего набора правок.
struct TextEdit {
    std::size_t offset = 0;
    std::size_t length = 0;
    std::string_view text;
};

enum class ChangeCause { Edit, Undo, Redo };

struct DocumentChange {
    ChangeCause cause;
    // Изменения в порядке применения: каждое — в координатах текста после предыдущих.
    std::span<const TextChange> changes;
    // Ссылки намеренно: событие — короткоживущее представление, живёт только во время emit.
    const TextSnapshot& before;  // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
    const TextSnapshot& after;   // NOLINT(cppcoreguidelines-avoid-const-or-ref-data-members)
    std::uint64_t version;  // версия после изменения
    // Выделения, которые следует установить виду-автору правки: для Edit —
    // selections_after из EditOptions, для Undo — сохранённые «до», для Redo — «после».
    // nullptr, если не известны (тогда виды переносят свои выделения через changes).
    const SelectionSet* selections;
};

// Что выяснилось при разборе байт файла (для предупреждений в UI).
struct LoadInfo {
    Encoding encoding = Encoding::Utf8;
    bool bom = false;
    LineEndingStats line_endings;  // статистика исходного файла
    bool lossy = false;            // декодирование заменило часть данных на U+FFFD
    bool invalid_utf8 = false;     // UTF-8 с невалидными байтами (сохранятся как есть)
    bool binary = false;           // похоже на бинарный файл
};

struct EditOptions {
    UndoGroup group = kNoUndoGroup;                  // ключ склейки в истории
    std::optional<History::Clock::time_point> time = std::nullopt;  // по умолчанию — Clock::now()
    // Выделения вида, сделавшего правку, — чтобы undo/redo вернули курсоры.
    std::optional<SelectionSet> selections_before = std::nullopt;
    std::optional<SelectionSet> selections_after = std::nullopt;
    // Новые метки в координатах ПОСЛЕ всей правки. Применяются до уведомления видов.
    std::span<const AutoPair> auto_pairs = {};  // NOLINT(readability-redundant-member-init)
};

// Неизменяемые данные для фоновой записи. Идентификатор истории нужен, чтобы
// отметить сохранённым именно этот текст, даже если пользователь уже печатает дальше.
struct DocumentSnapshot {
    TextSnapshot text;
    HistoryState state = 0;
    LineEnding line_ending = LineEnding::LF;
    Encoding encoding = Encoding::Utf8;
    bool bom = false;
    Status serialize(const std::function<Status(std::string_view)>& sink,
                     bool allow_lossy = false) const;
};

class Document {
public:
    using Clock = History::Clock;

    Document();  // пустой документ: UTF-8 без BOM, переводы строк LF
    explicit Document(std::string_view text, LineEnding fallback = native_line_ending());

    // Разбор сырых байт файла: BOM/кодировка, переводы строк. Буфер забирается без копии.
    static Document from_bytes(std::string&& bytes, LoadInfo* info = nullptr,
                               LineEnding fallback = native_line_ending());
    static Result<Document> from_bytes(std::string&& bytes, LoadInfo* info, LineEnding fallback,
                                       const std::function<bool()>& cancelled);

    Document(Document&&) noexcept = default;
    Document& operator=(Document&&) noexcept = default;
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
    ~Document() = default;

    // ---- текст
    const TextSnapshot& text() const noexcept { return text_; }
    TextSnapshot snapshot() const { return text_.snapshot(); }
    std::uint64_t version() const noexcept { return version_; }

    // ---- правки
    // Правки должны идти по возрастанию offset и не перекрываться (вставки в одну
    // точку допустимы и выполняются в порядке следования). Применяются атомарно:
    // при невалидном наборе документ не меняется и возвращается ошибка.
    Status apply(std::span<const TextEdit> edits, const EditOptions& options);
    Status apply(std::span<const TextEdit> edits) { return apply(edits, EditOptions{}); }
    Status insert(std::size_t offset, std::string_view text, const EditOptions& options = {});
    Status erase(std::size_t offset, std::size_t length, const EditOptions& options = {});
    Status replace(std::size_t offset, std::size_t length, std::string_view text,
                   const EditOptions& options = {});

    bool undo();
    bool redo();
    bool can_undo() const noexcept { return history_.can_undo(); }
    bool can_redo() const noexcept { return history_.can_redo(); }
    // Следующая правка начнёт новый шаг undo (курсор переместился и т. п.).
    void seal_undo_group() noexcept { history_.seal(); }
    const History& history() const noexcept { return history_; }
    const AutoPairs& auto_pairs() const noexcept { return auto_pairs_; }

    // ---- формат файла
    LineEnding line_ending() const noexcept { return line_ending_; }
    void set_line_ending(LineEnding e) noexcept;
    Encoding encoding() const noexcept { return encoding_; }
    bool has_bom() const noexcept { return bom_; }
    void set_encoding(Encoding e, bool bom) noexcept;

    // ---- только чтение (результаты поиска, справочные вкладки): правки и undo/redo
    // отклоняются; владелец меняет текст, временно снимая флаг (ScopedWritable).
    bool read_only() const noexcept { return read_only_; }
    void set_read_only(bool ro) noexcept { read_only_ = ro; }

    // ---- состояние сохранения
    // Текст или формат отличаются от последнего сохранённого (или загруженного) состояния.
    bool is_modified() const noexcept;
    void mark_saved() noexcept;
    DocumentSnapshot save_snapshot() const;
    void mark_saved(const DocumentSnapshot& snapshot) noexcept;

    // Байты файла в текущем формате, кусками в sink. Если текст нельзя без
    // потерь выразить в кодировке (невалидный UTF-8 → UTF-16), возвращает ошибку,
    // не дожидаясь конца — если только allow_lossy не разрешает замену на U+FFFD.
    using Sink = std::function<Status(std::string_view)>;
    Status serialize(const Sink& sink, bool allow_lossy = false) const;

    // ---- события
    Signal<const DocumentChange&>& on_change() noexcept { return changed_; }

private:
    Document(PieceTree&& text, LineEnding eol, Encoding enc, bool bom);
    static Document from_text(std::string_view text, LineEnding fallback);
    void notify(ChangeCause cause, std::span<const TextChange> changes, const TextSnapshot& before,
                const SelectionSet* selections);

    PieceTree text_;
    History history_;
    AutoPairs auto_pairs_;
    std::uint64_t version_ = 0;

    LineEnding line_ending_;
    bool read_only_ = false;
    Encoding encoding_ = Encoding::Utf8;
    bool bom_ = false;

    // Состояние на момент последнего сохранения/загрузки — для is_modified().
    struct SavedState {
        HistoryState text = 0;
        LineEnding line_ending;
        Encoding encoding;
        bool bom;
    } saved_;

    Signal<const DocumentChange&> changed_;
};

}  // namespace b3ed
