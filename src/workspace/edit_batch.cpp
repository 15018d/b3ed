// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "workspace/edit_batch.hpp"

#include <set>

namespace b3ed {

Status apply_edit_batch(std::span<BufferEdit> batch) {
    std::set<const Buffer*> seen;
    for (const auto& edit : batch) {
        if (!edit.buffer || !seen.insert(edit.buffer).second)
            return Error{0, "Repeated or missing edit buffer"};
        const Document& document = edit.buffer->document();
        if (document.version() != edit.version)
            return Error{0, "A document changed while preparing edits"};
        if (document.read_only()) return Error{0, "A document is read-only"};
        if (edit.buffer->changed_on_disk()) {
            if (edit.buffer->disk_verification())
                return Error{kDiskVerificationPending, "Verifying file contents"};
            return Error{0, "A file changed on disk; reload it before applying edits"};
        }
        std::size_t end = 0;
        for (const auto& replacement : edit.replacements) {
            if (replacement.range.end < replacement.range.start || replacement.range.start < end ||
                replacement.range.end > document.text().size())
                return Error{0, "Invalid or overlapping edit ranges"};
            end = replacement.range.end;
        }
    }
    for (auto& edit : batch)
        if (const auto status =
                apply_replacements(edit.buffer->document(), edit.selections, edit.replacements);
            !status)
            return status;
    return {};
}

}  // namespace b3ed
