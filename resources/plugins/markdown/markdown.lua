-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Ограниченный локальный разбор Markdown; никакого HTML, файлового I/O и сетевых запросов.
local api = require("b3ed")
local M = {}
local array = api.json.array
local function clean(text)
    return (text:gsub("[%z\1-\8\11-\31\127]", ""))
end
local function short(text, bytes)
    if #text <= bytes then return text end
    local last = bytes
    while last > 0 and text:byte(last + 1) >= 128 and text:byte(last + 1) < 192 do last = last - 1 end
    return text:sub(1, last) .. "…"
end
M.short = short

function M.inline(text)
    local spans, plain, pos = array(), {}, 1
    local function flush()
        if #plain > 0 then spans[#spans + 1] = {text = table.concat(plain)}; plain = {} end
    end
    while pos <= #text and #spans < 16 do
        local rest, handled = text:sub(pos), false
        local image, label, target = rest:match("^(!?)(%b[])(%b())")
        if label then
            flush()
            local caption = label:sub(2, -2)
            if image == "!" then caption = "Image: " .. caption .. " " .. target end
            spans[#spans + 1] = {text = caption, style = "link"}
            pos = pos + #image + #label + #target; handled = true
        else
            for _, pair in ipairs({{"`", "code"}, {"**", "strong"}, {"__", "strong"}, {"~~", "strike"}, {"*", "emphasis"}, {"_", "emphasis"}}) do
                local mark, style = pair[1], pair[2]
                if rest:sub(1, #mark) == mark then
                    local finish = text:find(mark, pos + #mark, true)
                    if finish and finish > pos + #mark then
                        flush(); spans[#spans + 1] = {text = text:sub(pos + #mark, finish - 1), style = style}
                        pos = finish + #mark; handled = true; break
                    end
                end
            end
        end
        if not handled then
            if text:sub(pos, pos) == "\\" and pos < #text and text:sub(pos + 1, pos + 1):match("%p") then pos = pos + 1 end
            plain[#plain + 1] = text:sub(pos, pos); pos = pos + 1
        end
    end
    if pos <= #text then plain[#plain + 1] = text:sub(pos) end
    flush(); return spans
end

function M.parse(text)
    local lines, offset, limited = {}, 0, false
    for line in (text .. "\n"):gmatch("(.-)\n") do
        if #lines >= 8192 then limited = true; break end
        lines[#lines + 1] = {text = line:gsub("\r$", ""), start = offset, finish = offset + #line}
        offset = offset + #line + 1
        if #lines % 64 == 0 then api.task_yield() end
    end
    local blocks, navigation, headings, tags = array(), array(), array(), array()
    local seen_tags, spans_total, text_bytes = {}, 0, 0
    local function add(kind, value, first, last, level, raw)
        if #blocks >= 128 or spans_total >= 384 or text_bytes >= 96000 then limited = true; return end
        local content = clean(value)
        local limit = math.min(16000, 96000 - text_bytes)
        if #content > limit then limited = true; content = short(content, limit) end
        local spans = raw and array({{text = content}}) or M.inline(content)
        text_bytes = text_bytes + #content
        spans_total = spans_total + #spans
        blocks[#blocks + 1] = {kind = kind, spans = spans, level = level or 1,
            source = {start = lines[first].start, finish = lines[last].finish}}
    end
    local function nav(label, group, start, finish, list)
        if #navigation >= 120 then limited = true; return end
        label = clean(label):gsub("\t", " ")
        if label == "" then return end
        local item = {label = short(label, 240), group = group, source = {start = start, finish = finish}}
        navigation[#navigation + 1] = item
        list[#list + 1] = item
    end
    local function scan_tags(line)
        -- Маска сохраняет исходные байты: диапазоны остаются точными и для Unicode.
        local masked = line.text:gsub("`[^`]*`", function(code) return string.rep(" ", #code) end)
        for at, tag in masked:gmatch("()#([%w_\128-\255][%w_/%-\128-\255]*)") do
            local before = at == 1 and " " or masked:sub(at - 1, at - 1)
            if before:match("[%s(,;]") and not seen_tags[tag] and #tag <= 120 then
                seen_tags[tag] = true
                nav("#" .. tag, "Tags", line.start + at - 1, line.start + at + #tag, tags)
            end
        end
    end
    local i = 1
    while i <= #lines do
        local line = lines[i].text
        local fence = line:match("^%s*(```+)") or line:match("^%s*(~~~+)")
        if fence then
            local first, code, length = i, {}, 0; i = i + 1
            while i <= #lines do
                local marker = lines[i].text:match("^%s*([`~]+)%s*$")
                if marker and marker == fence:sub(1, 1):rep(#marker) and #marker >= #fence then break end
                if length < 15000 then code[#code + 1] = lines[i].text; length = length + #lines[i].text + 1 else limited = true end
                i = i + 1
                if i % 32 == 0 then api.task_yield() end
            end
            add("code", table.concat(code, "\n"), first, math.min(i, #lines), 1, true)
        elseif line:match("^%s*$") then
            -- Пустая строка разделяет блоки.
        else
            scan_tags(lines[i])
            local marks, title = line:match("^%s*(#+)%s+(.+)$")
            local underline = lines[i + 1] and lines[i + 1].text:match("^%s*([=-]+)%s*$")
            if marks and #marks <= 6 then
                title = title:gsub("%s+#+%s*$", "")
                add("heading", title, i, i, #marks)
                nav(title, "Outline", lines[i].start, lines[i].finish, headings)
            elseif underline and #underline >= 3 and underline == underline:sub(1, 1):rep(#underline) then
                local level = underline:sub(1, 1) == "=" and 1 or 2
                add("heading", line, i, i + 1, level)
                nav(line, "Outline", lines[i].start, lines[i].finish, headings); i = i + 1
            elseif line:match("^%s*%-%-%-+%s*$") or line:match("^%s*%*%*%*+%s*$") or line:match("^%s*___+%s*$") then
                add("rule", "", i, i)
            elseif line:match("^%s*>") then
                add("quote", line:gsub("^%s*>%s?", ""), i, i)
            else
                local indent, bullet = line:match("^(%s*)[-+*]%s+(.+)$")
                if not bullet then indent, bullet = line:match("^(%s*)%d+[.)]%s+(.+)$") end
                if bullet then
                    local box, body = bullet:match("^%[([ xX])%]%s*(.*)$")
                    if box then bullet = (box == " " and "☐ " or "☑ ") .. body else bullet = "• " .. bullet end
                    add("list", bullet, i, i, math.min(6, (#indent // 2) + 1))
                elseif line:find("|", 1, true) then
                    if not line:match("^[%s|:%-]+$") then add("table_row", line, i, i, 1, true) end
                else
                    local first, paragraph = i, {line}
                    while lines[i + 1] and #table.concat(paragraph) < 14000 do
                        local next_line = lines[i + 1].text
                        if next_line:match("^%s*$") or next_line:match("^%s*[#>`~|%*%+%-]") or
                            next_line:match("^%s*%d+[.)]%s") or next_line:find("|", 1, true) or
                            (lines[i + 2] and lines[i + 2].text:match("^%s*[=-][=-][=-]+%s*$")) then break end
                        i = i + 1; scan_tags(lines[i]); paragraph[#paragraph + 1] = next_line
                    end
                    add("paragraph", table.concat(paragraph, " "), first, i)
                end
            end
        end
        i = i + 1
        if i % 32 == 0 then api.task_yield() end
    end
    -- Оглавление и теги сгруппированы независимо от порядка в тексте.
    navigation = array()
    for _, item in ipairs(headings) do navigation[#navigation + 1] = item end
    table.sort(tags, function(a, b) return a.label < b.label end)
    for _, item in ipairs(tags) do navigation[#navigation + 1] = item end
    if limited then blocks[#blocks + 1] = {kind = "quote", spans = array({{text = "Preview shortened: document exceeds display limits."}})} end
    return {blocks = blocks, navigation = navigation}
end
return M
