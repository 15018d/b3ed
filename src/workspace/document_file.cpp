// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/document_file.hpp"

#include <cerrno>
#include <format>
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
    auto doc = Document::from_bytes(std::move(file->bytes), &info, fallback, cancelled);
    if (!doc) return doc.error();
    if (cancelled && cancelled()) return Error{ECANCELED, "Loading cancelled"};
    return LoadedDocument{
        std::move(*doc),
        info,
        std::move(file->digest),
        std::move(file->revision),
    };
}

SavedDocument save_document_snapshot(const DocumentSnapshot& snapshot,
                                     const std::filesystem::path& path, const SaveOptions& options,
                                     const SavePolicy& policy,
                                     const std::function<bool()>& cancelled) {
    SavedDocument result;
    const auto fail = [&](const Error& error) {
        result.error = error;
        return result;
    };
    const auto stopped = [&] { return cancelled && cancelled(); };
    const auto cancel_error = [] { return Error{fs::kErrorWriteCancelled, "Saving cancelled"}; };
    if (stopped()) return fail(cancel_error());
    auto revision = fs::file_revision(path);
    if (!revision) return fail(revision.error());
    if (policy.protect_source && *revision != policy.revision) {
        if (!*revision || !policy.digest) return fail({fs::kErrorConflict, "File changed on disk"});
        auto verified = fs::verified_file_revision(path, *policy.digest, stopped);
        if (stopped()) return fail(cancel_error());
        if (!verified) return fail(verified.error());
        if (!*verified) return fail({fs::kErrorConflict, "File changed on disk"});
        revision = std::move(verified);
    }
    auto digest = fs::ContentDigest::create();
    if (!digest) return fail(digest.error());
    auto file = fs::AtomicFile::create(path);
    if (!file) return fail(file.error());
    constexpr std::size_t kFlushAt = std::size_t{256} * 1024;
    std::string buffer;
    buffer.reserve(kFlushAt + (std::size_t{8} * 1024));
    const Status status = snapshot.serialize(
        [&](std::string_view chunk) -> Status {
            if (stopped()) return cancel_error();
            if (auto updated = digest->update(chunk); !updated) return updated;
            buffer.append(chunk);
            if (buffer.size() < kFlushAt) return {};
            const auto written = file->write(buffer);
            buffer.clear();
            return written;
        },
        options.allow_lossy);
    if (!status)
        return fail({
            status.error().code,
            std::format("cannot save '{}': {}", fs::to_utf8(path), status.error().message),
        });
    if (stopped()) return fail(cancel_error());
    if (!buffer.empty()) {
        if (const auto written = file->write(buffer); !written) return fail(written.error());
    }
    auto fingerprint = digest->finish();
    if (!fingerprint) return fail(fingerprint.error());
    result.digest = std::move(*fingerprint);
    const auto check = [&]() -> Status {
        if (stopped()) return cancel_error();
        // Проверяем и пользовательское имя, и разрешённую цель симлинка.
        for (const auto& target : {path, file->target()}) {
            const auto current = fs::file_revision(target);
            if (!current) return current.error();
            if (*current != *revision)
                return Error{fs::kErrorConflict, "File changed while saving"};
        }
        return {};
    };
    const auto published = [&] {
        auto current = fs::file_revision(file->target());
        if (current) {
            result.revision = std::move(*current);
            if (!result.revision && !result.error)
                result.error = Error{fs::kErrorConflict, "File disappeared after saving"};
        } else if (!result.error) {
            result.error = current.error();
        }
        result.mtime = fs::modification_time(file->target());
        if (file->target() != path) {
            const auto logical = fs::file_revision(path);
            if (!logical)
                result.error = logical.error();
            else if (*logical != result.revision)
                result.error = Error{fs::kErrorConflict, "File path changed while saving"};
        }
    };
    const auto committed =
        file->commit_checked(!revision->has_value(), check, result.published, published);
    if (!committed && !result.error) result.error = committed.error();
    return result;
}

Result<std::string> save_document(Document& doc, const std::filesystem::path& path,
                                  const SaveOptions& options) {
    doc.seal_undo_group();
    const auto snapshot = doc.save_snapshot();
    auto result = save_document_snapshot(snapshot, path, options);
    if (result.error) return *result.error;
    doc.mark_saved(snapshot);
    return std::move(result.digest);
}

}  // namespace b3ed
