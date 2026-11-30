// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// PieceTree — хранилище текста документа.
//
// Устройство:
//  * Текст никогда не копируется при правках. Все байты лежат в Storage — наборе
//    append-only чанков (исходный файл + всё, что было напечатано).
//  * Документ — последовательность «кусков» (Piece): указатель на байты в Storage + длина.
//  * Куски организованы в персистентное декартово дерево (treap) по неявному ключу.
//    Каждый узел хранит суммы по поддереву: байты и переводы строк. Это даёт
//    O(log n) для вставки/удаления, offset ↔ line и выборки подстроки.
//  * Узлы неизменяемы: правка копирует только путь от корня (O(log n) узлов).
//    Поэтому Snapshot (копия корня) стоит O(1), потокобезопасен для чтения и
//    остаётся валидным сколько угодно — это база для фоновых задач и undo.
//
// Строки разделяются только '\n'. '\r' перед '\n' остаётся частью содержимого строки;
// нормализация CRLF — задача слоя Document.
//
// Потоки: PieceTree меняется из одного потока. Snapshot'ы можно читать из любых потоков
// одновременно с правками исходного дерева.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

#include "core/result.hpp"

namespace b3ed {

namespace piece_tree_detail {
struct Node;
class Storage;
}  // namespace piece_tree_detail

// Неизменяемое представление текста. Дешёво копируется.
class TextSnapshot {
public:
    TextSnapshot();

    std::size_t size() const noexcept;        // в байтах
    bool empty() const noexcept { return size() == 0; }
    std::size_t line_count() const noexcept;  // количество '\n' + 1

    // Байтовое смещение начала строки (0-based). line >= line_count() → size().
    std::size_t line_start(std::size_t line) const noexcept;
    // Байтовое смещение конца строки (позиция '\n' или size() для последней строки).
    std::size_t line_end(std::size_t line) const noexcept;
    // Номер строки, содержащей байт offset (offset == size() → последняя строка).
    std::size_t line_of_offset(std::size_t offset) const noexcept;

    // Подстрока [offset, offset + len), обрезается по концу текста.
    std::string substr(std::size_t offset, std::size_t len) const;
    std::string text() const { return substr(0, size()); }
    // Содержимое строки без завершающего '\n'.
    std::string line(std::size_t line) const;
    char at(std::size_t offset) const noexcept;  // offset < size()

    // Непрерывный кусок текста, содержащий байт offset, и его начало в документе.
    // Для offset >= size() — пустой. Основа для быстрого последовательного чтения
    // (см. TextReader в text_nav): соседние байты читаются без спуска по дереву.
    struct Chunk {
        std::string_view data;
        std::size_t start = 0;
    };
    Chunk chunk_at(std::size_t offset) const noexcept;

    // Обход текста кусками без копирования. fn(std::string_view) -> bool (false = стоп).
    template <class Fn>
    void for_each_chunk(std::size_t offset, std::size_t len, Fn&& fn) const;

    // Количество кусков (для тестов/диагностики).
    std::size_t piece_count() const noexcept;

protected:
    friend class PieceTree;
    using NodePtr = std::shared_ptr<const piece_tree_detail::Node>;
    using ChunkFn = bool (*)(void* ctx, std::string_view chunk);
    std::size_t line_end_from(std::size_t line_start) const noexcept;
    void visit_chunks(std::size_t offset, std::size_t len, void* ctx, ChunkFn fn) const;

    NodePtr root_;
    std::shared_ptr<piece_tree_detail::Storage> storage_;  // держит байты живыми
};

template <class Fn>
// NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward): fn вызывается многократно как lvalue
void TextSnapshot::for_each_chunk(std::size_t offset, std::size_t len, Fn&& fn) const {
    visit_chunks(offset, len, &fn, [](void* ctx, std::string_view chunk) -> bool {
        return (*static_cast<std::remove_reference_t<Fn>*>(ctx))(chunk);
    });
}

// Изменяемый текст. Не копируется (две копии писали бы в одно Storage);
// для чтения из других потоков используйте snapshot().
class PieceTree : public TextSnapshot {
public:
    PieceTree();
    explicit PieceTree(std::string_view initial);  // копирует текст
    // Забирает буфер строки без копирования (для загрузки больших файлов).
    static PieceTree adopt(std::string&& text);
    static Result<PieceTree> adopt(std::string&& text, const std::function<bool()>& cancelled);

    PieceTree(const PieceTree&) = delete;
    PieceTree& operator=(const PieceTree&) = delete;
    PieceTree(PieceTree&&) noexcept = default;
    PieceTree& operator=(PieceTree&&) noexcept = default;
    ~PieceTree() = default;

    void insert(std::size_t offset, std::string_view text);
    void erase(std::size_t offset, std::size_t len);

    // Набор замен [offset, offset + length) → text: по возрастанию offset, без
    // пересечений, смещения — в координатах до применения (проверяет вызывающий).
    // Много правок относительно числа кусков (мультикурсоры) — дерево строится
    // заново за один проход O(куски + правки); мало — точечные split/merge.
    struct Edit {
        std::size_t offset = 0;
        std::size_t length = 0;
        std::string_view text;
    };
    void apply(std::span<const Edit> edits);
    void replace(std::size_t offset, std::size_t len, std::string_view text) {
        erase(offset, len);
        insert(offset, text);
    }

    // Вернуть текст к ранее снятому снапшоту этого же дерева (основа undo). O(1).
    void restore(const TextSnapshot& snapshot);

    // Явное копирование полей вместо неявного slicing'а PieceTree → TextSnapshot.
    TextSnapshot snapshot() const {
        TextSnapshot s;
        s.root_ = root_;
        s.storage_ = storage_;
        return s;
    }

private:
    Status build(const char* data, std::size_t size, const std::function<bool()>& cancelled = {});
    uint32_t next_priority() noexcept;
    uint64_t rng_ = 0x9E3779B97F4A7C15ull;
};

}  // namespace b3ed
