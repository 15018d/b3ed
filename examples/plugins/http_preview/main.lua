-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Явная загрузка текстового ресурса в панель; снимок документа не отправляется.
local api = require("b3ed")
api.register_command("fetch", function(ctx, args)
    local url = args.url or ctx.settings.url
    if not ctx.buffer or url == "" then
        api.status("Open a document and set plugin_settings.http_preview.url or provide a URL")
        return
    end
    api.start_task({id = "preview"}, function()
        return api.http_request({url = url, max_response_bytes = 60000, timeout_ms = 5000})
    end, function(original, answer)
        if not answer.ok then
            api.status("HTTP task failed: " .. answer.error:sub(1, 512))
        elseif not answer.value.ok then
            api.status("HTTP request failed (" .. answer.value.error.code .. ")")
        else
            api.show_panel({id = "response", title = "HTTP Preview",
                text = "HTTP " .. answer.value.status .. "\n\n" .. answer.value.body})
        end
    end)
end)
