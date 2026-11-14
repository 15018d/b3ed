// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/snippet_session.hpp"

#include <algorithm>
#include <functional>
#include <ranges>
#include <set>

#include "core/grapheme.hpp"
#include "core/line_endings.hpp"

namespace b3ed {
namespace {
bool parent_of(const SnippetField& ancestor, const SnippetField& descendant) {
    return std::ranges::find(descendant.parents, ancestor.ordinal) != descendant.parents.end();
}
std::size_t field_count(const std::vector<PlacedSnippet>& snippets) {
    std::size_t count = 0;
    for (const auto& item : snippets) count += item.snippet.fields.size();
    return count;
}
}  // namespace
Selection snippet_initial_selection(const ExpandedSnippet& snippet, std::size_t offset) {
    const SnippetField* first = nullptr;
    for (const auto& field : snippet.fields) {
        if (field.transform) continue;
        if (!first || (field.index != 0 && (first->index == 0 || field.index < first->index)))
            first = &field;
    }
    if (!first) return Selection::caret(offset + snippet.text.size());
    return Selection::range(offset + first->range.start, offset + first->range.end);
}

void SnippetSession::start(const Document& doc, SelectionSet& selections,
                           std::vector<PlacedSnippet> snippets, std::size_t primary_instance) {
    cancel();
    if (snippets.size() > 64 || field_count(snippets) > kMaxSnippetFields) return;
    current_.primary = primary_instance;
    for (auto& placed : snippets) {
        for (auto& field : placed.snippet.fields) {
            field.range.start += placed.offset;
            field.range.end += placed.offset;
        }
        current_.instances.push_back({
            std::move(placed.snippet.fields),
            {placed.offset, placed.offset + placed.snippet.text.size()},
        });
    }
    const auto order = indices();
    if (order.empty()) return;
    current_.index = order.front();
    active_ = true;
    auto after = selected(current_);
    for (const auto& sel : after)
        if (!grapheme::is_boundary(doc.text(), sel.start()) ||
            !grapheme::is_boundary(doc.text(), sel.end())) {
            cancel();
            return;
        }
    selections = std::move(after);
    remember(doc.history().current_state());
}

std::vector<SnippetSession::Binding> SnippetSession::bindings(const Frame& frame) {
    std::vector<Binding> out;
    for (std::size_t i = 0; i < frame.instances.size(); ++i) {
        const auto& fields = frame.instances[i].fields;
        for (std::size_t j = 0; j < fields.size(); ++j)
            if (!fields[j].transform && fields[j].index == frame.index) {
                out.push_back({i, j});
                break;
            }
    }
    return out;
}
SelectionSet SnippetSession::selected(const Frame& frame, std::span<const std::size_t> offsets,
                                      bool whole) {
    std::vector<Selection> out;
    std::size_t primary = 0;
    if (frame.index == 0) {
        for (std::size_t i = 0; i < frame.instances.size(); ++i) {
            const auto& instance = frame.instances[i];
            auto final = Selection::caret(instance.scope.end);
            for (const auto& field : instance.fields)
                if (field.index == 0 && !field.transform) {
                    final = Selection::range(field.range.start, field.range.end);
                    break;
                }
            if (i == frame.primary) primary = out.size();
            out.push_back(final);
        }
    } else {
        for (const auto& binding : bindings(frame)) {
            const auto range = frame.instances[binding.instance].fields[binding.field].range;
            if (binding.instance == frame.primary) primary = out.size();
            const auto caret =
                offsets.empty() ? range.end : range.start + offsets[binding.instance];
            out.push_back(whole ? Selection::range(range.start, range.end)
                                : Selection::caret(caret));
        }
    }
    return SelectionSet(std::move(out), primary);
}
bool SnippetSession::valid_for(const SelectionSet& selections) const noexcept {
    if (!active_) return false;
    std::size_t n = 0;
    for (const auto& instance : current_.instances) {
        const auto found = std::ranges::find_if(instance.fields, [&](const SnippetField& f) {
            return !f.transform && f.index == current_.index;
        });
        if (found == instance.fields.end()) continue;
        if (n == selections.size() || selections[n].start() < found->range.start ||
            selections[n].end() > found->range.end)
            return false;
        ++n;
    }
    return n == selections.size();
}
bool SnippetSession::has_choices() const noexcept {
    if (!active_) return false;
    for (const auto& instance : current_.instances)
        for (const auto& field : instance.fields)
            if (field.index == current_.index && !field.transform && field.choices &&
                field.choices->size() > 1)
                return true;
    return false;
}
void SnippetSession::cancel() noexcept {
    active_ = false;
    current_ = {};
    frames_.clear();
}
void SnippetSession::restore(HistoryState state) {
    const auto found = frames_.find(state);
    if (found == frames_.end()) {
        current_ = {};
        active_ = false;
    } else {
        current_ = found->second;
        active_ = current_.index != 0;
    }
}
void SnippetSession::remember(HistoryState state) {
    if (!active_) return;
    frames_[state] = current_;
    std::size_t total = 0;
    for (const auto& [unused, frame] : frames_)
        for (const auto& instance : frame.instances) total += instance.fields.size();
    while (frames_.size() > 128 || total > 8192) {
        for (const auto& instance : frames_.begin()->second.instances)
            total -= instance.fields.size();
        frames_.erase(frames_.begin());
    }
}
std::vector<std::uint32_t> SnippetSession::indices() const {
    std::set<std::uint32_t> all;
    for (const auto& instance : current_.instances)
        for (const auto& field : instance.fields)
            if (!field.transform && field.index != 0) all.insert(field.index);
    return {all.begin(), all.end()};
}

Status SnippetSession::apply(Document& doc, SelectionSet& selections, std::vector<Update> updates,
                             Frame next, std::span<const std::size_t> offsets, bool whole) {
    std::ranges::stable_sort(
        updates, [](const Update& a, const Update& b) { return a.range.start < b.range.start; });
    std::vector<TextEdit> edits;
    edits.reserve(updates.size());
    for (const auto& update : updates)
        edits.push_back({update.range.start, update.range.length(), update.text});
    // Перенос справа налево совпадает с порядком TextChange у Document. Для
    // соседних пустых полей одного смещения недостаточно: учитываем ordinal.
    for (const auto& update : std::views::reverse(updates)) {
        const TextChange change{update.range.start, update.range.length(), update.text.size()};
        const auto& old_fields = current_.instances[update.instance].fields;
        const auto edited = std::ranges::find(old_fields, update.ordinal, &SnippetField::ordinal);
        if (edited == old_fields.end()) return Error{0, "Snippet field disappeared"};
        for (std::size_t i = 0; i < next.instances.size(); ++i) {
            auto& instance = next.instances[i];
            const bool own = i == update.instance;
            const auto empty_bias = i < update.instance ? Bias::Before : Bias::After;
            if (instance.scope.empty()) {
                instance.scope.end =
                    map_offset(instance.scope.end, change, own ? Bias::After : empty_bias);
                instance.scope.start =
                    map_offset(instance.scope.start, change, own ? Bias::Before : empty_bias);
            } else {
                instance.scope.start =
                    map_offset(instance.scope.start, change, own ? Bias::Before : Bias::After);
                instance.scope.end =
                    map_offset(instance.scope.end, change, own ? Bias::After : Bias::Before);
            }
            for (auto& field : instance.fields) {
                const bool inside =
                    own && (field.ordinal == edited->ordinal || parent_of(field, *edited));
                if (field.range.empty() && !inside) {
                    const auto bias =
                        own && field.ordinal < edited->ordinal ? Bias::Before : Bias::After;
                    field.range.start = field.range.end =
                        map_offset(field.range.start, change, bias);
                } else {
                    field.range.start =
                        map_offset(field.range.start, change, inside ? Bias::Before : Bias::After);
                    field.range.end =
                        map_offset(field.range.end, change, inside ? Bias::After : Bias::Before);
                }
            }
        }
    }
    auto after = selected(next, offsets, whole);
    std::size_t total_bytes = 0;
    for (const auto& instance : next.instances) total_bytes += instance.scope.length();
    if (total_bytes > kMaxSnippetBytes) return Error{0, "Snippet session is too large"};
    applying_ = true;
    auto status = doc.apply(edits, {.selections_before = selections, .selections_after = after});
    applying_ = false;
    if (!status) return status;
    current_ = std::move(next);
    selections = std::move(after);
    remember(doc.history().current_state());
    for (const auto& sel : selections)
        if (!grapheme::is_boundary(doc.text(), sel.start()) ||
            !grapheme::is_boundary(doc.text(), sel.end())) {
            cancel();
            break;
        }
    return {};
}

std::optional<Status> SnippetSession::edit(Document& doc, SelectionSet& selections,
                                           SnippetEdit action,
                                           std::span<const std::string_view> texts) {
    if (!valid_for(selections)) {
        cancel();
        return std::nullopt;
    }
    // Выделение есть лишь у первого обычного повтора каждого экземпляра.
    // Одинаковую относительную правку применяем ко всем его обычным повторам.
    const auto bound = bindings(current_);
    if (action == SnippetEdit::Insert && texts.size() != 1 && texts.size() != bound.size())
        return Error{0, "Snippet insert count mismatch"};
    Frame next = current_;
    std::vector<Update> updates;
    std::vector<std::size_t> offsets(current_.instances.size());
    std::size_t work = 0;
    for (std::size_t n = 0; n < bound.size(); ++n) {
        const auto binding = bound[n];
        const auto& instance = current_.instances[binding.instance];
        const auto& canonical = instance.fields[binding.field];
        TextRange range{selections[n].start(), selections[n].end()};
        if (range.empty() && action != SnippetEdit::Insert) {
            if (action == SnippetEdit::Backspace)
                range = grapheme::backward_range(doc.text(), range.start);
            if (action == SnippetEdit::Delete)
                range = grapheme::forward_range(doc.text(), range.start);
            if (action == SnippetEdit::WordBackspace)
                range.start = word_start_left(doc.text(), range.start);
            if (action == SnippetEdit::WordDelete)
                range.end = word_end_right(doc.text(), range.end);
        }
        if (range.start < canonical.range.start || range.end > canonical.range.end) {
            cancel();
            return std::nullopt;
        }
        std::string text;
        if (action == SnippetEdit::Insert) {
            text = texts[texts.size() == 1 ? 0 : n];
            normalize_to_lf(text);
        }
        const auto a = range.start - canonical.range.start;
        const auto b = range.end - canonical.range.start;
        offsets[binding.instance] = a + text.size();
        if (range.empty() && text.empty()) continue;
        auto& fields = next.instances[binding.instance].fields;
        std::erase_if(fields, [&](const SnippetField& field) {
            return std::ranges::any_of(instance.fields, [&](const SnippetField& ancestor) {
                return !ancestor.transform && ancestor.index == current_.index &&
                       parent_of(ancestor, field);
            });
        });
        for (const auto& field : instance.fields) {
            if (field.transform || field.index != current_.index) continue;
            if (b > field.range.length()) return Error{0, "Snippet mirrors have different lengths"};
            work += text.size() + b - a;
            if (work > kMaxSnippetBytes) return Error{0, "Snippet edit is too large"};
            updates.push_back({
                binding.instance,
                field.ordinal,
                {field.range.start + a, field.range.start + b},
                text,
            });
        }
    }
    return apply(doc, selections, std::move(updates), std::move(next), offsets, false);
}

Status SnippetSession::move(Document& doc, SelectionSet& selections, bool previous) {
    if (!valid_for(selections)) {
        cancel();
        return {};
    }
    // Преобразования вычисляются до первой правки, включая зависимости внутри
    // родительского значения. Ошибка оставляет и текст, и текущую позицию прежними.
    std::vector<Update> updates;
    for (std::size_t i = 0; i < current_.instances.size(); ++i) {
        const auto& fields = current_.instances[i].fields;
        std::map<std::size_t, std::string> computed;
        std::set<std::size_t> visiting;
        std::size_t computed_bytes = 0;
        Status error;
        std::function<std::string(const SnippetField&, unsigned)> resolve =
            [&](const SnippetField& transformed, unsigned depth) -> std::string {
            if (const auto found = computed.find(transformed.ordinal); found != computed.end())
                return found->second;
            if (depth >= 64 || !visiting.insert(transformed.ordinal).second) {
                error = Error{0, "Cyclic snippet transform"};
                return {};
            }
            std::string value;
            const auto source = std::ranges::find_if(fields, [&](const SnippetField& field) {
                return !field.transform && field.index == transformed.index;
            });
            if (source != fields.end()) {
                value = doc.text().substr(source->range.start, source->range.length());
                for (const auto& field : std::views::reverse(fields))
                    if (field.transform && parent_of(*source, field)) {
                        const auto text = resolve(field, depth + 1);
                        value.replace(field.range.start - source->range.start, field.range.length(),
                                      text);
                    }
            }
            const auto text = transform_snippet_value(*transformed.transform, value);
            visiting.erase(transformed.ordinal);
            if (!text) {
                error = text.error();
                return {};
            }
            computed_bytes += text->size();
            if (computed_bytes > kMaxSnippetBytes) {
                error = Error{0, "Snippet transformations are too large"};
                return {};
            }
            computed[transformed.ordinal] = *text;
            return *text;
        };
        for (const auto& field : fields)
            if (field.transform) {
                const auto text = resolve(field, 0);
                if (!error) return error;
                if (text != doc.text().substr(field.range.start, field.range.length()))
                    updates.push_back({i, field.ordinal, field.range, text});
            }
    }
    const auto order = indices();
    const auto at = std::ranges::find(order, current_.index);
    Frame next = current_;
    if (previous)
        next.index = at == order.begin() ? current_.index : *std::prev(at);
    else
        next.index = at != order.end() && std::next(at) != order.end() ? *std::next(at) : 0;
    const auto status = apply(doc, selections, std::move(updates), std::move(next));
    if (status && current_.index == 0) cancel();
    return status;
}

Status SnippetSession::choose(Document& doc, SelectionSet& selections, bool previous) {
    if (!valid_for(selections)) {
        cancel();
        return {};
    }
    std::vector<Update> updates;
    for (const auto& binding : bindings(current_)) {
        const auto& field = current_.instances[binding.instance].fields[binding.field];
        if (!field.choices || field.choices->empty()) return {};
        const auto value = doc.text().substr(field.range.start, field.range.length());
        auto const at = std::ranges::find(*field.choices, value);
        std::size_t index =
            at == field.choices->end() ? 0 : static_cast<std::size_t>(at - field.choices->begin());
        if (previous)
            index = index == 0 ? field.choices->size() - 1 : index - 1;
        else if (at != field.choices->end())
            index = (index + 1) % field.choices->size();
        for (const auto& mirror : current_.instances[binding.instance].fields)
            if (!mirror.transform && mirror.index == current_.index)
                updates.push_back(
                    {binding.instance, mirror.ordinal, mirror.range, (*field.choices)[index]});
    }
    return apply(doc, selections, std::move(updates), current_);
}
}  // namespace b3ed
