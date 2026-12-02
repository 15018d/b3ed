-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Заметки в обычных UTF-8-файлах; исходная версия диска принадлежит буферу.
local api = require("b3ed")
local notes = {}
local max_bytes = 131072
local max_notes = 16

local function notify(message)
    api.status(message)
    api.log(message)
end

local function editable(ctx)
    if not ctx.buffer or not ctx.text or ctx.read_only then
        notify("Open a writable text buffer for the note")
        return false
    end
    if #ctx.text > max_bytes then
        notify("Notes supports buffers up to 128 KiB")
        return false
    end
    return true
end

local function capacity(buffer)
    if not notes[buffer] then
        local count = 0
        for _ in pairs(notes) do count = count + 1 end
        if count >= max_notes then
            notify("Close a bound note buffer before opening another (limit: 16)")
            return false
        end
    end
    return true
end

local function target(ctx, args)
    local path = args.path or ctx.settings.path
    if type(path) ~= "string" or path == "" then
        notify("Set plugin_settings.notes.path or provide a note path")
        return
    end
    if not capacity(ctx.buffer) then return end
    return {path = path, base = args.base}
end

local function completed(operation, answer, buffer)
    if not answer.ok then
        notify("Note " .. operation .. " task failed: " .. answer.error:sub(1, 512))
        return
    end
    local result = answer.value
    if not result.ok then
        if result.publication == "unknown" or result.publication == "complete" then
            -- Повторная запись без новой загрузки после неизвестного исхода опасна.
            notes[buffer] = nil
            notify("Check the note on disk and load it again before saving")
        end
        notify("Note " .. operation .. " failed (" .. result.error.code .. "): " .. result.error.message:sub(1, 512))
        return
    end
    return result
end

api.register_command("load", function(ctx, args)
    if not editable(ctx) then return end
    local note = target(ctx, args)
    if not note then return end
    api.start_task({id = "note"}, function()
        return api.read_text_file({path = note.path, base = note.base, max_bytes = max_bytes, timeout_ms = 5000})
    end, function(original, answer)
        local result = completed("load", answer, original.buffer)
        if not result then return end
        -- Другие буферы могли заполнить кеш, пока чтение ожидало диск.
        if not capacity(original.buffer) then return end
        api.edit({{start = 0, finish = #original.text, text = result.text}})
        notes[original.buffer] = {path = note.path, base = note.base, text = result.text}
        notify("Note loaded")
    end)
end)

api.register_command("create", function(ctx, args)
    if not editable(ctx) then return end
    local note = target(ctx, args)
    if not note then return end
    api.start_task({id = "note"}, function(original)
        return api.create_text_file({path = note.path, base = note.base, text = original.text, timeout_ms = 5000})
    end, function(original, answer)
        if not completed("create", answer, original.buffer) then return end
        if not capacity(original.buffer) then
            notify("Note created on disk; close a bound note buffer and load this file to bind it")
            return
        end
        notes[original.buffer] = {path = note.path, base = note.base, text = original.text}
        notify("Note created")
    end)
end)

api.register_command("save", function(ctx, args)
    if not editable(ctx) then return end
    local note = notes[ctx.buffer]
    if not note then
        notify("Load or create a note in this buffer before saving")
        return
    end
    local bound_path = note.path
    if note.base and not bound_path:match("^[/\\]") and not bound_path:match("^%a:[/\\]") then bound_path = note.base .. "/" .. bound_path end
    if args.path and args.path ~= bound_path then
        notify("Load or create the selected path before saving")
        return
    end
    -- Не перечитываем диск перед заменой: это скрыло бы внешнюю правку за время ввода.
    api.start_task({id = "note"}, function(original)
        return api.replace_text_file({path = note.path, base = note.base, text = original.text,
            expected_text = note.text, timeout_ms = 5000})
    end, function(original, answer)
        if not completed("save", answer, original.buffer) then return end
        notes[original.buffer] = {path = note.path, base = note.base, text = original.text}
        notify("Note saved")
    end)
end)

api.register_command("open", function(ctx)
    if not editable(ctx) then return end
    local note = notes[ctx.buffer]
    local path = note and note.path or ctx.settings.path
    ---@cast path string
    if note and note.base and not path:match("^[/\\]") and not path:match("^%a:[/\\]") then path = note.base .. "/" .. path end
    api.show_form({id = "note", title = "Note", focus = true,
        fields = {{id = "path", label = "Path", text = path}},
        actions = {
            {id = "load", label = "Load", command = "load"},
            {id = "create", label = "Create", command = "create"},
            {id = "save", label = "Save", command = "save"}
        }, message = "Load or create a note; Escape returns to the editor"})
end)

api.on("document_closed", function(ctx)
    notes[ctx.buffer] = nil
end)
