-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Вывод отделён от документа: один id заменяет или накапливает отчёты плагина.
local api = require("b3ed")

local function summary(ctx, append)
    if not ctx.text then
        api.status("This document is too large for a summary")
        return
    end
    local _, newlines = ctx.text:gsub("\n", "")
    api.show_panel({
        id = "summary",
        title = "Document Summary",
        text = string.format("Bytes: %d\nLines: %d\nSelections: %d\n\n",
            #ctx.text, newlines + 1, #ctx.selections),
        append = append,
        focus = true,
    })
end

api.register_command("summary", function(ctx) summary(ctx, false) end)
api.register_command("append", function(ctx) summary(ctx, true) end)
api.register_command("close", function() api.close_panel("summary") end)
