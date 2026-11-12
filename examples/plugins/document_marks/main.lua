-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Смещения Lua — байты с единицы, API — полуоткрытые диапазоны с нуля.
local api = require("b3ed")

local function occurrences(text, word)
    local ranges, from = {}, 1
    while #ranges < 512 do
        local start, finish = text:find(word, from, true)
        if not start then break end
        ranges[#ranges + 1] = {start = start - 1, finish = finish}
        from = finish + 1
    end
    return ranges
end

api.register_command("mark", function(ctx)
    if not ctx.text then
        api.status("Document text is unavailable for scanning")
        return
    end
    local todos = occurrences(ctx.text, "TODO")
    local fixmes = occurrences(ctx.text, "FIXME")
    api.set_decorations({id = "todos", ranges = todos, style = "background", color = "warning"})
    api.set_decorations({id = "fixmes", ranges = fixmes, style = "underline", color = "error"})
    api.status(string.format("Marked %d TODO and %d FIXME (up to 512 each)", #todos, #fixmes))
end)

api.register_command("clear", function()
    api.clear_decorations("todos")
    api.clear_decorations("fixmes")
end)
