-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Читает диск независимо от несохранённого буфера; путь может быть вне проекта.
local api = require("b3ed")

api.register_command("show", function(ctx, args)
    local path = args.path or ctx.path
    if not ctx.buffer or not path or path == "" then
        api.status("Open a document and provide a file path")
        return
    end
    api.start_task({id = "file"}, function()
        return api.read_text_file({path = path, base = args.base, max_bytes = 65536, timeout_ms = 5000})
    end, function(original, result)
        if not result.ok then
            api.status("File read failed: " .. result.error:sub(1, 512))
        elseif not result.value.ok then
            api.status("File read failed: " .. result.value.error.message:sub(1, 512))
        else
            api.show_panel({id = "file", title = "File from Disk", text = result.value.text})
        end
    end)
    api.status("Reading file...")
end)
