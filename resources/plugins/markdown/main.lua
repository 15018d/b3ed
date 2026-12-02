-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
local api = require("b3ed")
local markdown = require("markdown")
local opened = {}
local function is_markdown(ctx)
    local path = (ctx.path or ""):lower()
    return ctx.language == "markdown" or path:match("%.md$") or path:match("%.markdown$") or path:match("%.mdown$")
end
local function check_markdown(ctx)
    if not is_markdown(ctx) then api.status("Open a Markdown file (.md, .markdown or .mdown)"); return false end
    return true
end
local function readable(ctx)
    if not check_markdown(ctx) then return false end
    if ctx.text then return true end
    api.status(ctx.text_status == "too_large" and "This tool requires a Markdown document up to 1 MiB"
        or "This tool requires a valid UTF-8 snapshot")
    return false
end
local function preview(ctx, show)
    if not ctx.text then return end
    api.start_task({id = "preview"}, function(original)
        return markdown.cached(original)
    end, function(original, result)
        if not result.ok then api.status("Preview failed: " .. result.error:sub(1, 512)); return end
        local view = result.value
        view.id = "preview." .. original.buffer
        view.title = "Markdown Preview"
        view.show = show
        api.show_document_view(view)
    end)
end
api.register_command("preview", function(ctx)
    if not readable(ctx) then return end
    if not opened[ctx.buffer] then
        local count = 0
        for _ in pairs(opened) do count = count + 1 end
        if count >= 8 then api.status("Close a Markdown document before opening another preview"); return end
    end
    opened[ctx.buffer] = true
    preview(ctx, true)
end)
api.on("document_changed", function(ctx)
    if opened[ctx.buffer] and is_markdown(ctx) then preview(ctx, false) end
end)
api.on("document_closed", function(ctx)
    markdown.forget(ctx.buffer)
    if not opened[ctx.buffer] then return end
    opened[ctx.buffer] = nil
    api.cancel_task("preview")
    api.close_panel("preview." .. ctx.buffer)
end)
api.register_command("outline", function(ctx)
    if not readable(ctx) then return end
    api.start_task({id = "outline"}, function(original) return markdown.cached(original).navigation end,
        function(_, result)
            if not result.ok then api.status("Outline failed"); return end
            local items, ranges = api.json.array(), {}
            for index, item in ipairs(result.value) do
                local id = "entry." .. index
                items[#items + 1] = {id = id, label = item.label, detail = item.group}
                ranges[id] = item.source
            end
            if #items == 0 then api.status("No headings or tags in this document"); return end
            api.quick_pick({placeholder = "Go to heading or tag", items = items}, function(_, answer)
                if not answer.cancelled and ranges[answer.id] then api.run_command("editor.select_range", ranges[answer.id]) end
            end)
        end)
end)
local function wrap(ctx, left, right)
    if not check_markdown(ctx) or ctx.read_only then return end
    if ctx.selections_truncated or #ctx.selections > 128 then api.status("Select at most 128 ranges"); return end
    if #ctx.selections == 1 and ctx.selections[1].start == ctx.selections[1].finish then
        if not ctx.text and not ctx.selections[1].text then api.status("The caret text is unavailable"); return end
        api.run_command("editor.insert_snippet", {text = left .. "${1:text}" .. right .. "$0"})
        return
    end
    local edits = {}
    for _, selection in ipairs(ctx.selections) do
        local text = ctx.text and ctx.text:sub(selection.start + 1, selection.finish) or selection.text
        if not text then api.status("Selection text is unavailable"); return end
        edits[#edits + 1] = {start = selection.start, finish = selection.finish,
            text = left .. text .. right}
    end
    if #edits > 0 then api.edit(edits) end
end
api.register_command("toggle_task", function(ctx)
    if readable(ctx) and not ctx.read_only then api.run_command("editor.toggle_markdown_task") end
end)
api.register_command("bold", function(ctx) wrap(ctx, "**", "**") end)
api.register_command("italic", function(ctx) wrap(ctx, "*", "*") end)
api.register_command("code", function(ctx) wrap(ctx, "`", "`") end)
local templates = {
    {id = "heading", label = "Heading", detail = "Section title", text = "## ${1:Title}\n$0", snippet = true},
    {id = "link", label = "Link", detail = "Label and destination", text = "[${1:label}](${2:path})$0", snippet = true},
    {id = "code_block", label = "Code block", detail = "Fenced code", text = "```${1:language}\n${2:code}\n```\n$0", snippet = true},
    {id = "task", label = "Task", detail = "Checklist item", text = "- [ ] ${1:task}\n$0", snippet = true},
    {id = "table", label = "Table", detail = "Two columns", text = "| ${1:Column} | ${2:Column} |\n| --- | --- |\n| ${3:Value} | ${4:Value} |\n$0", snippet = true},
    {id = "quote", label = "Quote", detail = "Block quote", text = "> ${1:quote}\n$0", snippet = true},
    {id = "bold", label = "Bold", detail = "Strong emphasis", text = "**${1:text}**$0", snippet = true},
    {id = "italic", label = "Italic", detail = "Emphasis", text = "*${1:text}*$0", snippet = true},
}
for _, template in ipairs(templates) do
    if template.id == "link" or template.id == "code_block" or template.id == "task" or template.id == "table" then
        api.register_command(template.id, function(ctx)
            if readable(ctx) and not ctx.read_only then api.run_command("editor.insert_snippet", {text = template.text}) end
        end)
    end
end
api.on("completion_requested", function(ctx, args)
    if not is_markdown(ctx) or not ctx.text or ctx.read_only or #ctx.selections ~= 1 then return end
    local caret = ctx.selections[1].start
    local before = ctx.text:sub(1, caret)
    local tag = before:match("#([%w_/%-\128-\255]*)$")
    local line = before:match("([^\n]*)$")
    local slash = line:match("^%s*/([%a_]*)$")
    if not tag and not slash and not args.explicit then return end
    local prefix = tag or slash or ""
    local start = caret - #prefix
    if slash then start = start - 1 end
    api.start_task({id = "completion"}, function(original)
        local items = api.json.array()
        if tag then
            for _, item in ipairs(markdown.cached(original).navigation) do
                if item.group == "Tags" and item.label:sub(2) ~= prefix then
                    items[#items + 1] = {label = item.label:sub(2), detail = "Document tag", text = item.label:sub(2)}
                end
            end
        else
            for _, item in ipairs(templates) do
                items[#items + 1] = {label = slash and "/" .. item.label or item.label, detail = item.detail, text = item.text, snippet = item.snippet}
            end
        end
        return {start = start, finish = caret, items = items}
    end, function(_, result)
        if result.ok then api.show_completions(result.value) end
    end)
end)
