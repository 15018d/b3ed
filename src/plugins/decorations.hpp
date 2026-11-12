// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#pragma once
// Наборы оформления принадлежат плагину и документу. Правка снимает весь снимок;
// виды разделяют неизменяемые данные, Lua получает только проверяемые сообщения.
#include "core/document.hpp"
#include "core/json.hpp"
#include "core/text_decoration.hpp"
#include <map>

namespace b3ed::plugins {
struct DecorationOperation {
    std::string id;
    std::vector<TextDecoration> ranges;
};
Result<DecorationOperation> parse_decorations(const json::Value& value, bool clear = false);
class DecorationStore {
public:
    using Snapshot = std::shared_ptr<const std::vector<TextDecoration>>;
    DecorationStore() = default;
    DecorationStore(const DecorationStore&) = delete;
    DecorationStore& operator=(const DecorationStore&) = delete;
    DecorationStore(DecorationStore&&) = delete;
    DecorationStore& operator=(DecorationStore&&) = delete;
    ~DecorationStore() = default;
    Status apply(std::string_view owner, std::uint64_t buffer, const std::shared_ptr<Document>& document,
                 std::span<const DecorationOperation> operations);
    Snapshot snapshot(std::uint64_t buffer) const;
    void remove_owner(std::string_view owner);
    void remove_buffer(std::uint64_t buffer);
    void clear();
    std::function<void(std::uint64_t)> on_changed;
private:
    using Key = std::pair<std::string, std::string>;
    using Sets = std::map<Key, std::vector<TextDecoration>>;
    struct Entry {
        std::weak_ptr<Document> document;
        Connection changed;
        Sets sets;
        Snapshot snapshot;
    };
    void rebuild(std::uint64_t buffer);
    std::map<std::uint64_t, Entry> buffers_;
};
}  // namespace b3ed::plugins
