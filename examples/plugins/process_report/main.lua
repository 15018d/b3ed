-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Анализ снимка внешней программой; пользователь задаёт argv только в своём конфиге.
local api = require("b3ed")

-- Панели принимают LF; внешние программы Windows обычно возвращают CRLF.
local function display_text(text)
    return (text:gsub("\r\n", "\n"):gsub("\r", "\n"))
end

api.register_command("run", function(ctx, args)
    local cwd = args.cwd or (ctx.path and ctx.path:match("^(.*[/\\])[^/\\]+$"))
    if not ctx.text or not cwd then
        api.status("Open a saved text document or provide an absolute working directory")
        return
    end
    if #ctx.text > 900000 then
        api.status("Process Report supports snapshots up to 900000 bytes")
        return
    end
    local argv = ctx.settings.argv
    ---@cast argv string[]
    api.start_task({id = "report"}, function(original)
        return api.run_process({argv = argv, cwd = cwd, stdin = original.text, max_output_bytes = 65536, timeout_ms = 5000})
    end, function(original, answer)
        if not answer.ok then
            api.status("Process task failed: " .. answer.error:sub(1, 512))
        elseif not answer.value.ok then
            api.status("Process failed: " .. answer.value.error.message:sub(1, 512))
        else
            local result = answer.value
            api.show_panel({id = "report", title = "Process Report",
                text = "Exit code: " .. result.exit_code .. "\n\nstdout:\n" .. display_text(result.stdout) .. "\n\nstderr:\n" .. display_text(result.stderr)})
        end
    end)
end)
