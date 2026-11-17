-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Ожидание не блокирует ввод и соседние плагины; правка документа отменяет отчёт.
local api = require("b3ed")

api.register_command("show", function(ctx)
    if not ctx.text then
        api.status("Document text is unavailable")
        return
    end
    api.start_task({id = "report"}, function(original)
        api.task_sleep(500)
        local _, newlines = original.text:gsub("\n", "")
        return {bytes = #original.text, lines = newlines + 1}
    end, function(original, result)
        if not result.ok then
            api.status("Report failed: " .. result.error:sub(1, 512))
            return
        end
        api.show_panel({
            id = "report",
            title = "Document Report",
            text = "Path: " .. original.path .. "\nBytes: " .. result.value.bytes
                .. "\nLines: " .. result.value.lines .. "\n",
        })
    end)
    api.status("Preparing document report...")
end)
