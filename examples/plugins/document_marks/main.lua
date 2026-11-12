-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Смещения Lua — байты с единицы, API — полуоткрытые диапазоны с нуля.
local api = require("b3ed")
local disabled = {}

local function occurrences(text, word)
    local ranges, from = {}, 1
    if word == "" then return ranges end
    while #ranges < 512 do
        local start, finish = text:find(word, from, true)
        if not start then break end
        ranges[#ranges + 1] = {start = start - 1, finish = finish}
        from = finish + 1
        if #ranges % 128 == 0 then api.task_yield() end
    end
    return ranges
end

local function scan(ctx, quiet)
    if not ctx.settings.enabled and quiet then return end
    if not ctx.text then
        if not quiet then api.status("Document text is unavailable for scanning") end
        return
    end
    api.start_task({id = "scan"}, function(original)
        return {todos = occurrences(original.text, original.settings.todo_word), fixmes = occurrences(original.text, "FIXME")}
    end, function(original, result)
        if not result.ok then api.status("Mark scan failed: " .. result.error:sub(1, 512)); return end
        local todos, fixmes = result.value.todos, result.value.fixmes
        api.set_decorations({id = "todos", ranges = todos, style = "background", color = "warning"})
        api.set_decorations({id = "fixmes", ranges = fixmes, style = "underline", color = "error"})
        if not quiet then api.status(string.format("Marked %d TODO and %d FIXME (up to 512 each)", #todos, #fixmes)) end
    end)
end

api.register_command("mark", function(ctx)
    if ctx.buffer then disabled[ctx.buffer] = nil end
    scan(ctx, false)
end)

api.register_command("clear", function(ctx)
    if not ctx.buffer then api.status("No source document"); return end
    disabled[ctx.buffer] = true
    api.cancel_task("scan")
    api.clear_decorations("todos")
    api.clear_decorations("fixmes")
end)

api.on("document_opened", function(ctx) scan(ctx, true) end)
api.on("document_changed", function(ctx)
    if not disabled[ctx.buffer] then scan(ctx, true) end
end)
api.on("document_closed", function(ctx)
    disabled[ctx.buffer] = nil
    api.cancel_task("scan")
end)
