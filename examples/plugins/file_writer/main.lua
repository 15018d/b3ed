-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Экспорт снимка в отдельный файл; повторная запись сравнивает исходный текст с диском.
local api = require("b3ed")

for _, mode in ipairs({"create", "replace"}) do
    local replace = mode == "replace"
    api.register_command(mode, function(ctx, args)
        local path = args.path or (ctx.path and ctx.path ~= "" and ctx.path .. ".export.txt")
        if not ctx.buffer or not ctx.text or not path then
            api.status("Open a text document and provide an export path")
            return
        end
        if #ctx.text > 500000 then
            api.status("Export supports documents up to 500000 bytes")
            return
        end
        api.start_task({id = "export"}, function(original)
            local options = {path = path, base = args.base, text = original.text}
            if replace then
                local before = api.read_text_file({path = path, base = args.base, max_bytes = 500000})
                if not before.ok then return before end
                options.expected_text = before.text
                return api.replace_text_file(options)
            end
            return api.create_text_file(options)
        end, function(original, answer)
            if not answer.ok then
                api.status("Export task failed: " .. answer.error:sub(1, 512))
            elseif not answer.value.ok then
                local result = answer.value
                if result.publication == "unknown" or result.publication == "complete" then
                    api.status("Check the export on disk before retrying: " .. result.error.message:sub(1, 512))
                else
                    api.status("Export failed: " .. result.error.message:sub(1, 512))
                end
            else
                api.status("Snapshot exported")
            end
        end)
    end)
end
