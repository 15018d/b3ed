// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "workspace/session_restorer.hpp"

#include <cerrno>
#include <format>

#include "platform/fs.hpp"

namespace b3ed {
namespace {
Result<std::unique_ptr<Buffer>> restore_buffer(const SessionBuffer& saved, int number,
                                               RestoredSession& result,
                                               const std::function<bool()>& cancelled) {
    std::unique_ptr<Buffer> buffer;
    if (saved.path) {
        auto opened = Buffer::open(*saved.path, cancelled);
        if (cancelled && cancelled()) return Error{ECANCELED, "Session loading cancelled"};
        if (!opened && !saved.unsaved) return opened.error();
        if (opened) {
            buffer = std::move(*opened);
        } else {
            result.warnings.push_back(
                std::format("Recovered {}: {}", fs::to_utf8(*saved.path), opened.error().message));
            buffer = std::make_unique<Buffer>(std::make_shared<Document>(), number);
            buffer->set_display_name("Recovered " + fs::to_utf8(saved.path->filename()));
        }
        if (!saved.unsaved && !buffer->disk_revision()) return std::unique_ptr<Buffer>{};
    } else {
        buffer = std::make_unique<Buffer>(std::make_shared<Document>(), number);
    }
    if (saved.unsaved) {
        const auto& text = *saved.unsaved;
        const bool missing =
            buffer->path() && (text.disk_missing || (text.disk_mtime && !buffer->disk_mtime()));
        bool changed = text.disk_revision
                           ? buffer->disk_revision().value_or("") != *text.disk_revision
                           : mtime_ticks(buffer->disk_mtime()) != text.disk_mtime;
        auto revision = text.disk_revision;
        if (changed && !missing && text.disk_digest && buffer->disk_digest() == text.disk_digest) {
            changed = false;
            revision = buffer->disk_revision().value_or("");
        }
        if (!revision && changed) revision = "legacy-conflict1";
        const auto status =
            buffer->restore_unsaved(text.text.text(), text.line_ending, text.encoding, text.bom,
                                    missing, std::move(revision), text.disk_digest);
        if (!status) return status.error();
        if (buffer->path() && buffer->is_modified() &&
            (missing || changed || buffer->changed_on_disk())) {
            buffer->auto_save().on_disk_conflict();
            result.changed.push_back(buffer->name());
        }
    }
    if (!buffer->load_warning().empty()) result.warnings.push_back(buffer->load_warning());
    return buffer;
}
}  // namespace
SessionRestorer::SessionRestorer(std::filesystem::path directory, std::function<void()> wake,
                                 Load loader)
    : worker_([this, directory = std::move(directory), wake = std::move(wake),
               loader = loader ? std::move(loader)
                               : SessionRestorer::load](const std::stop_token& stop) {
          auto result = loader(directory, [&] { return stop.stop_requested(); });
          {
              const std::scoped_lock lock(mutex_);
              result_.emplace(std::move(result));
              ready_ = true;
          }
          if (wake) wake();
      }) {}
SessionRestorer::~SessionRestorer() {
    worker_.request_stop();
}
std::optional<Result<RestoredSession>> SessionRestorer::take() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(result_, std::nullopt);
}
Result<RestoredSession> SessionRestorer::load(const std::filesystem::path& directory,
                                              const std::function<bool()>& cancelled) {
    RestoredSession result;
    SessionStore store(directory);
    auto session = store.load(result.warnings, cancelled, true);
    if (!session) return session.error();
    result.session = std::move(*session);
    if (!result.session) return result;
    result.buffers.reserve(result.session->buffers.size());
    for (const auto& saved : result.session->buffers) {
        if (cancelled && cancelled()) return Error{ECANCELED, "Session loading cancelled"};
        auto buffer =
            restore_buffer(saved, static_cast<int>(result.buffers.size() + 1), result, cancelled);
        if (cancelled && cancelled()) return Error{ECANCELED, "Session loading cancelled"};
        if (buffer) {
            result.buffers.push_back(std::move(*buffer));
        } else {
            result.warnings.push_back(buffer.error().message);
            result.buffers.push_back(nullptr);
        }
    }
    return result;
}
}  // namespace b3ed
