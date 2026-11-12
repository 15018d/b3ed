-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Выбор не удерживает RPC: callback получает исходный неизменяемый снимок.
local api = require("b3ed")
local pairs_by_id = {
    parentheses = {"(", ")"},
    brackets = {"[", "]"},
    quotes = {'"', '"'},
}

api.register_command("surround", function(ctx)
    if ctx.read_only or ctx.selections_truncated or not ctx.text then
        api.status("This document cannot be transformed")
        return
    end
    api.quick_pick({
        placeholder = "Surround selections with...",
        items = {
            {id = "parentheses", label = "Parentheses", hint = "(text)"},
            {id = "brackets", label = "Square brackets", hint = "[text]"},
            {id = "quotes", label = "Double quotes", hint = '\"text\"'},
        },
    }, function(original, result)
        if result.cancelled then return end
        local pair = pairs_by_id[result.id]
        if not pair then return end
        local edits = {}
        for _, selection in ipairs(original.selections) do
            if selection.finish > selection.start then
                local text = original.text:sub(selection.start + 1, selection.finish)
                edits[#edits + 1] = {
                    start = selection.start, finish = selection.finish,
                    text = pair[1] .. text .. pair[2],
                }
            end
        end
        if #edits > 0 then api.edit(edits) end
    end)
end)
