// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/document_file.hpp"

#include <format>
#include <cerrno>
#include <string>
#include <utility>

#include "platform/content_digest.hpp"
#include "platform/fs.hpp"

namespace b3ed {

Result<LoadedDocument> load_document(const std::filesystem::path& path, LineEnding fallback,
                                     const std::function<bool()>& cancelled) {
    auto file = fs::read_file_snapshot(path, cancelled);
    if (!file) return file.error();
    if (cancelled && cancelled()) return Error{ECANCELED, "Loading cancelled"};
    LoadInfo info;
    Document doc = Document::from_bytes(std::move(file->bytes), &info, fallback);
    if (cancelled && cancelled()) return Error{ECANCELED, "Loading cancelled"};
    return LoadedDocument{std::move(doc), info, std::move(file->digest), std::move(file->revision)};
}

Result<std::string> save_document(Document& doc, const std::filesystem::path& path,
                                  const SaveOptions& options) {
    auto digest = fs::ContentDigest::create();
    if (!digest) return digest.error();
    auto file = fs::AtomicFile::create(path);
    if (!file) return file.error();

    // Буферизуем: куски piece tree мелкие (≤ 2 КБ), а системный вызов на каждый — дорого.
    constexpr std::size_t kFlushAt = std::size_t{256} * 1024;
    std::string buffer;
    buffer.reserve(kFlushAt + (std::size_t{8} * 1024));
    const Status st = doc.serialize(
        [&](std::string_view chunk) -> Status {
            if (auto status = digest->update(chunk); !status) return status;
            buffer.append(chunk);
            if (buffer.size() < kFlushAt) return {};
            Status w = file->write(buffer);
            buffer.clear();
            return w;
        },
        options.allow_lossy);
    if (!st) return Error{st.error().code, std::format("cannot save '{}': {}", fs::to_utf8(path), st.error().message)};
    if (!buffer.empty()) {
        if (const auto w = file->write(buffer); !w) return w.error();
    }
    auto fingerprint = digest->finish();
    if (!fingerprint) return fingerprint.error();
    if (const auto c = file->commit(); !c) return c.error();

    doc.mark_saved();
    return std::move(*fingerprint);
}

}  // namespace b3ed
