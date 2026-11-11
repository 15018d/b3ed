-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
local M = {}
function M.selections(ctx, transform)
    local edits = {}
    for _, selection in ipairs(ctx.selections) do
        if selection.finish > selection.start then
            local before = ctx.text:sub(selection.start + 1, selection.finish)
            local after = transform(before)
            if after ~= before then
                edits[#edits + 1] = {start = selection.start, finish = selection.finish, text = after}
            end
        end
    end
    return edits
end
return M
