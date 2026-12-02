-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Обработчики собирают правки относительно одного неизменяемого снимка.
local api = require("b3ed")
local transform = require("lib.transform")

api.register_command("uppercase", function(ctx)
    if ctx.read_only or not ctx.text or ctx.selections_truncated then
        api.status("This document cannot be transformed")
        return
    end
    local edits = transform.selections(ctx, string.upper)
    if #edits > 0 then api.edit(edits) end
end)

api.register_command("surround", function(ctx, args)
    if ctx.read_only or not ctx.text or ctx.selections_truncated then return end
    local left, right = args.left or "[", args.right or "]"
    local edits = transform.selections(ctx, function(text) return left .. text .. right end)
    if #edits > 0 then api.edit(edits) end
end)

api.on("document_saved", function(ctx)
    api.log("Saved " .. ctx.path)
end)
