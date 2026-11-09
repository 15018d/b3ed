// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#pragma once
// Текстовые WorkspaceEdit: строгий разбор всего ответа и планирование правок по
// снапшоту. Ошибка одного файла отклоняет ответ целиком; файловые операции не заявлены.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/replace.hpp"
#include "lsp/locations.hpp"

namespace b3ed::lsp {

struct ServerTextEdit {
    Location location;
    std::string text;
};
struct DocumentEdit {
    std::filesystem::path path;
    std::optional<std::int64_t> version;
    std::vector<ServerTextEdit> edits;
};

Result<std::vector<DocumentEdit>> parse_workspace_edit(const json::Value& result);
Result<std::vector<TextReplacement>> plan_text_edits(const std::vector<ServerTextEdit>& edits,
                                                     const TextSnapshot& text, Encoding encoding);
// TextEdit[] | null от форматирования: строгий разбор, общий текст по краям
// исключается из правок, чтобы не сдвигать курсоры в неизменённых частях.
Result<std::vector<TextReplacement>> plan_formatting(const json::Value& result,
                                                     const TextSnapshot& text, Encoding encoding);
// Проверка prepareRename: Range, {range, placeholder}, {defaultBehavior:true} или null.
Result<std::string> prepare_rename_name(const json::Value& result, const TextSnapshot& text,
                                        std::size_t caret, Encoding encoding, std::string fallback);

}  // namespace b3ed::lsp
