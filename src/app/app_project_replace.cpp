// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Выбор замен в предпросмотре и применение по одному файлу за проход цикла событий.
#include "app/editor_app.hpp"
#include "workspace/edit_batch.hpp"

namespace b3ed::app {

void EditorApp::toggle_preview_item() {
    auto* view = group_->active();
    auto* buffer = buffer_of(view);
    if (!replace_preview_ || !search_done_reported_ || replace_preview_->finished ||
        replace_preview_->applying || !view || !buffer || buffer->id() != results_buffer_id_)
        return;
    auto& doc = buffer->document();
    const auto row = doc.text().line_of_offset(view->controller().selections().primary().head);
    auto& files = replace_preview_->files;
    auto it = files.upper_bound(row);
    if (it == files.begin()) return;
    --it;
    auto& file = it->second;
    bool* selected = &file.included;
    auto marker = it->first;
    if (row != marker) {
        auto match = file.matches.upper_bound(row);
        if (match == file.matches.begin()) return;
        --match;
        if (row - match->first > 1) return;
        marker = match->first;
        selected = &match->second;
    }
    *selected = !*selected;
    write_results(doc, doc.text().line_start(marker) + 1, 1, *selected ? "x" : " ");
}

void EditorApp::apply_preview() {
    if (!replace_preview_ || !search_done_reported_ || replace_preview_->finished ||
        replace_preview_->applying || !active_buffer() ||
        active_buffer()->id() != results_buffer_id_)
        return;
    replace_preview_->applying = true;
    set_status("Applying selected replacements…", false);
    platform_->wake();
}

void EditorApp::poll_preview() {
    if (!replace_preview_) return;
    auto& preview = *replace_preview_;
    auto* results = workspace_.find(results_buffer_id_);
    if (!results) {
        if (preview.read) preview.read->cancel();
        if (preview.write) preview.write->cancel();
        replace_preview_.reset();
        return;
    }
    if (!preview.applying) return;
    auto it = preview.files.lower_bound(preview.next_line);
    if (it == preview.files.end()) {
        preview.applying = false;
        preview.finished = true;
        const auto summary =
            std::format("Changed {} files; skipped {}. Run a new preview to retry.",
                        preview.changed, preview.skipped);
        write_results(results->document(), results->document().text().size(), 0, summary + "\n");
        set_status(summary, preview.skipped != 0);
        return;
    }
    auto& file = it->second;
    const auto advance = [&] {
        preview.next_line = it->first + 1;
        preview.read.reset();
        preview.write.reset();
        platform_->wake();
    };
    const auto skip = [&](std::string_view reason) {
        ++preview.skipped;
        write_results(results->document(), results->document().text().size(), 0,
                      std::format("Skipped {}: {}\n", display_path(file.path), reason));
        advance();
    };
    if (preview.write) {
        if (!preview.write->ready()) return;
        const auto saved = preview.write->result();
        if (saved.published) ++preview.changed;
        if (saved.error) {
            if (!saved.published) {
                skip(saved.error->message);
                return;
            }
            write_results(results->document(), results->document().text().size(), 0,
                          std::format("{}: {}\n", display_path(file.path), saved.error->message));
        }
        advance();
        return;
    }
    if (!file.included ||
        std::ranges::none_of(file.matches, [](const auto& item) { return item.second; })) {
        advance();
        return;
    }
    Buffer* buffer = workspace_.find(file.path);
    std::unique_ptr<Buffer> loaded;
    const auto original = preview.open_versions.find(file.path);
    if (saving_path(file.path)) {
        skip("save in progress");
        return;
    }
    if (original != preview.open_versions.end()) {
        if (!buffer || buffer->id() != original->second.first ||
            buffer->document().version() != original->second.second) {
            skip("document changed since preview");
            return;
        }
    } else {
        if (buffer) {
            skip("file opened since preview");
            return;
        }
        if (!preview.read) {
            preview.read = file_reader_->submit(file.path);
            return;
        }
        if (!preview.read->ready()) return;
        auto reply = preview.read->take();
        if (!reply || !*reply) {
            skip(reply ? reply->error().message : "read cancelled");
            return;
        }
        loaded = std::move((**reply).buffer);
        buffer = loaded.get();
        if (!buffer->disk_digest() || *buffer->disk_digest() != file.digest) {
            skip("file changed since preview");
            return;
        }
    }
    if (!buffer->load_warning().empty()) {
        skip(buffer->load_warning());
        return;
    }
    BufferEdit edit;
    edit.buffer = buffer;
    edit.version = buffer->document().version();
    const auto views = views_of(*buffer);
    if (!views.empty()) edit.selections = views.front()->controller().selections();
    const auto& text = buffer->document().text();
    for (const auto& [line, included] : file.matches) {
        if (!included) continue;
        const auto& target = result_lines_.at(line);
        edit.replacements.push_back(
            {{offset_of(text, target.start), offset_of(text, target.end)}, preview.replacement});
    }
    if (const auto applied = apply_edit_batch(std::span(&edit, 1)); !applied) {
        if (applied.error().code == kDiskVerificationPending && !loaded) return;
        skip(applied.error().message);
        return;
    }
    if (loaded) {
        preview.write = file_saver_->submit(buffer->document().save_snapshot(), file.path,
                                            {true, buffer->disk_revision(), buffer->disk_digest()});
        if (!preview.write) skip("save queue is full");
    } else {
        ++preview.changed;
        advance();
    }
}

}  // namespace b3ed::app
