// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/document.hpp"

#include <cerrno>
#include <format>
#include <ranges>
#include <utility>

#include "core/utf8.hpp"

namespace b3ed {

Document::Document() : Document(PieceTree(), native_line_ending(), Encoding::Utf8, false) {}

Document::Document(PieceTree&& text, LineEnding eol, Encoding enc, bool bom)
    : text_(std::move(text)),
      line_ending_(eol),
      encoding_(enc),
      bom_(bom),
      saved_{history_.current_state(), eol, enc, bom} {}

Document::Document(std::string_view text, LineEnding fallback)
    : Document(from_text(text, fallback)) {}

Document Document::from_text(std::string_view text, LineEnding fallback) {
    std::string normalized(text);
    const LineEndingStats stats = normalize_to_lf(normalized);
    return Document(PieceTree::adopt(std::move(normalized)), stats.dominant(fallback),
                    Encoding::Utf8, false);
}

Document Document::from_bytes(std::string&& bytes, LoadInfo* info, LineEnding fallback) {
    return from_bytes(std::move(bytes), info, fallback, {}).value();
}

Result<Document> Document::from_bytes(std::string&& bytes, LoadInfo* info, LineEnding fallback,
                                      const std::function<bool()>& cancelled) {
    const auto stopped = [&] { return cancelled && cancelled(); };
    if (stopped()) return Error{ECANCELED, "Decoding cancelled"};
    LoadInfo li;
    const auto det = detect_encoding(bytes);
    li.encoding = det.encoding;
    li.bom = det.bom;
    std::string text;
    if (det.encoding == Encoding::Utf8) {
        if (det.bom) bytes.erase(0, bom_bytes(Encoding::Utf8).size());
        text = std::move(bytes);
        li.binary = looks_binary(text);
        const auto valid = utf8::is_valid(text, cancelled);
        if (!valid) return valid.error();
        li.invalid_utf8 = !*valid;
    } else {
        auto decoded =
            decode_to_utf8(std::string_view(bytes).substr(bom_bytes(det.encoding).size()),
                           det.encoding, cancelled);
        if (!decoded) return decoded.error();
        std::string().swap(bytes);
        text = std::move(decoded->utf8);
        li.lossy = decoded->lossy;
    }
    auto stats = li.binary ? count_line_endings(text, cancelled) : normalize_to_lf(text, cancelled);
    if (!stats) return stats.error();
    li.line_endings = *stats;
    const auto eol = li.binary ? LineEnding::LF : stats->dominant(fallback);
    auto tree = PieceTree::adopt(std::move(text), cancelled);
    if (!tree) return tree.error();
    if (stopped()) return Error{ECANCELED, "Decoding cancelled"};
    if (info) *info = li;
    return Document(std::move(*tree), eol, det.encoding, det.bom);
}

// ------------------------------------------------------------------- правки

Status Document::apply(std::span<const TextEdit> edits, const EditOptions& options) {
    if (read_only_) return Error{0, "the document is read-only"};
    // Проверяем весь набор до первой мутации — правка атомарна.
    const std::size_t size = text_.size();
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const TextEdit& e = edits[i];
        if (e.offset > size || e.length > size - e.offset)
            return Error{0, std::format("edit #{} [{}, +{}) is out of bounds (size {})", i, e.offset,
                                        e.length, size)};
        if (i > 0 && edits[i - 1].offset + edits[i - 1].length > e.offset)
            return Error{0, std::format("edit #{} overlaps or is out of order", i)};
    }

    const TextSnapshot before = text_.snapshot();

    // Нормализованные копии текстов с '\r'. reserve обязателен: string_view на
    // строки (в том числе короткие, SSO) не должны инвалидироваться при росте вектора.
    std::vector<std::string> normalized;
    normalized.reserve(edits.size());
    std::vector<PieceTree::Edit> tree_edits;
    tree_edits.reserve(edits.size());
    for (const TextEdit& e : edits) {
        std::string_view text = e.text;
        if (text.find('\r') != std::string_view::npos) {
            normalize_to_lf(normalized.emplace_back(text));
            text = normalized.back();
        }
        if (e.length == 0 && text.empty()) continue;
        tree_edits.push_back({e.offset, e.length, text});
    }

    // Подписчикам — в порядке «с конца к началу»: правки левее не сдвигаются от
    // правок правее, поэтому исходные смещения сразу дают последовательный список.
    std::vector<TextChange> changes;
    changes.reserve(tree_edits.size());
    for (const PieceTree::Edit& e : std::views::reverse(tree_edits))
        changes.push_back({e.offset, e.length, e.text.size()});
    text_.apply(tree_edits);

    if (changes.empty()) return {};

    history_.record({before, text_.snapshot(), changes, options.selections_before,
                     options.selections_after, options.group, options.time.value_or(Clock::now())});
    // Принимаем только диапазоны настоящих скобок в новом тексте.
    std::vector<AutoPair> valid_pairs;
    for (const auto& pair : options.auto_pairs)
        if (pair.open < pair.close && pair.close < text_.size() &&
            closing_bracket(text_.at(pair.open)) != '\0' &&
            closing_bracket(text_.at(pair.open)) == text_.at(pair.close))
            valid_pairs.push_back(pair);
    auto_pairs_.edit(changes, valid_pairs, history_.current_state());
    notify(ChangeCause::Edit, changes, before,
           options.selections_after ? &*options.selections_after : nullptr);
    return {};
}

Status Document::insert(std::size_t offset, std::string_view text, const EditOptions& options) {
    const TextEdit e{offset, 0, text};
    return apply(std::span(&e, 1), options);
}

Status Document::erase(std::size_t offset, std::size_t length, const EditOptions& options) {
    const TextEdit e{offset, length, {}};
    return apply(std::span(&e, 1), options);
}

Status Document::replace(std::size_t offset, std::size_t length, std::string_view text,
                         const EditOptions& options) {
    const TextEdit e{offset, length, text};
    return apply(std::span(&e, 1), options);
}

bool Document::undo() {
    if (read_only_) return false;
    const History::Entry* e = history_.undo();
    if (!e) return false;
    const TextSnapshot before = text_.snapshot();
    text_.restore(e->before);
    auto_pairs_.restore(history_.current_state());
    const std::vector<TextChange> inv = inverse_changes(e->changes);
    notify(ChangeCause::Undo, inv, before, e->selections_before ? &*e->selections_before : nullptr);
    return true;
}

bool Document::redo() {
    if (read_only_) return false;
    const History::Entry* e = history_.redo();
    if (!e) return false;
    const TextSnapshot before = text_.snapshot();
    text_.restore(e->after);
    auto_pairs_.restore(history_.current_state());
    notify(ChangeCause::Redo, e->changes, before, e->selections_after ? &*e->selections_after : nullptr);
    return true;
}

void Document::notify(ChangeCause cause, std::span<const TextChange> changes,
                      const TextSnapshot& before, const SelectionSet* selections) {
    ++version_;
    const TextSnapshot after = text_.snapshot();
    changed_.emit(DocumentChange{cause, changes, before, after, version_, selections});
}

// ------------------------------------------------------------- формат/сохранение

void Document::set_line_ending(LineEnding e) noexcept { line_ending_ = e; }

void Document::set_encoding(Encoding e, bool bom) noexcept {
    encoding_ = e;
    bom_ = bom;
}

bool Document::is_modified() const noexcept {
    return history_.current_state() != saved_.text || line_ending_ != saved_.line_ending ||
           encoding_ != saved_.encoding || bom_ != saved_.bom;
}

void Document::mark_saved() noexcept {
    saved_ = {history_.current_state(), line_ending_, encoding_, bom_};
}

DocumentSnapshot Document::save_snapshot() const {
    return {snapshot(), history_.current_state(), line_ending_, encoding_, bom_};
}

void Document::mark_saved(const DocumentSnapshot& snapshot) noexcept {
    saved_ = {snapshot.state, snapshot.line_ending, snapshot.encoding, snapshot.bom};
}

Status Document::serialize(const Sink& sink, bool allow_lossy) const {
    return save_snapshot().serialize(sink, allow_lossy);
}

Status DocumentSnapshot::serialize(const std::function<Status(std::string_view)>& sink,
                                   bool allow_lossy) const {
    if (bom) {
        if (auto st = sink(bom_bytes(encoding)); !st) return st;
    }

    // Частый формат уже совпадает с байтами дерева: не копируем каждый кусок
    // через два промежуточных буфера. Невалидный UTF-8 сохраняется как прежде.
    if (encoding == Encoding::Utf8 && line_ending == LineEnding::LF) {
        Status result;
        text.for_each_chunk(0, text.size(), [&](std::string_view chunk) {
            result = sink(chunk);
            return static_cast<bool>(result);
        });
        return result;
    }

    Utf8Encoder encoder(encoding);
    std::string converted;
    std::string encoded;
    Status result;
    const auto lossy_error = [] {
        return Error{0, "text contains invalid UTF-8 that cannot be represented in the target encoding"};
    };

    text.for_each_chunk(0, text.size(), [&](std::string_view chunk) {
        converted.clear();
        encoded.clear();
        append_converted(converted, chunk, line_ending);
        encoder.feed(converted, encoded);
        if (encoder.lossy() && !allow_lossy) {
            result = lossy_error();
            return false;
        }
        result = sink(encoded);
        return static_cast<bool>(result);
    });
    if (!result) return result;

    encoded.clear();
    encoder.finish(encoded);
    if (encoder.lossy() && !allow_lossy) return lossy_error();
    if (!encoded.empty()) return sink(encoded);
    return {};
}

}  // namespace b3ed
