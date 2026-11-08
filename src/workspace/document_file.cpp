// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/document_file.hpp"

#include <format>
#include <string>
#include <utility>

#include "platform/fs.hpp"

namespace b3ed {

Result<LoadedDocument> load_document(const std::filesystem::path& path, LineEnding fallback) {
    auto bytes = fs::read_file(path);
    if (!bytes) return bytes.error();
    LoadInfo info;
    Document doc = Document::from_bytes(std::move(*bytes), &info, fallback);
    return LoadedDocument{std::move(doc), info};
}

Status save_document(Document& doc, const std::filesystem::path& path, const SaveOptions& options) {
    auto file = fs::AtomicFile::create(path);
    if (!file) return file.error();

    // Буферизуем: куски piece tree мелкие (≤ 2 КБ), а системный вызов на каждый — дорого.
    constexpr std::size_t kFlushAt = std::size_t{256} * 1024;
    std::string buffer;
    buffer.reserve(kFlushAt + (std::size_t{8} * 1024));
    const Status st = doc.serialize(
        [&](std::string_view chunk) -> Status {
            buffer.append(chunk);
            if (buffer.size() < kFlushAt) return {};
            Status w = file->write(buffer);
            buffer.clear();
            return w;
        },
        options.allow_lossy);
    if (!st) return Error{st.error().code, std::format("cannot save '{}': {}", fs::to_utf8(path), st.error().message)};
    if (!buffer.empty()) {
        if (auto w = file->write(buffer); !w) return w;
    }
    if (auto c = file->commit(); !c) return c;

    doc.mark_saved();
    return {};
}

}  // namespace b3ed
