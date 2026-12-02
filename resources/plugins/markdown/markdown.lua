-- SPDX-License-Identifier: GPL-3.0-or-later
-- Copyright (C) 2026 The b3ed Authors
-- Ограниченный разбор с исходными диапазонами; завершённый результат общий для инструментов.
local api = require("b3ed")
local M, cache, clock = {}, {}, 0
local array = api.json.array
local function clean(text) return (text:gsub("[%z\1-\8\11-\31\127]", "")) end
local function short(text, bytes)
    if #text <= bytes then return text end
    local last = bytes
    while last > 0 and text:byte(last + 1) >= 128 and text:byte(last + 1) < 192 do last = last - 1 end
    return text:sub(1, last) .. "…"
end
M.short = short
local function word(c) return c ~= "" and c:match("[%w_\128-\255]") ~= nil end
local function whitespace(c) return c == "" or c:match("%s") ~= nil end
local function run(text, at, mark)
    local finish = at
    while text:sub(finish, finish) == mark do finish = finish + 1 end
    return finish - at
end
local function code_end(text, at, width)
    local next_at = at + width
    while true do
        local found = text:find("`", next_at, true)
        if not found then return nil end
        local length = run(text, found, "`")
        if length == width then return found end
        next_at = found + length
    end
end
local function balanced(text, at, left, right)
    local depth, pos = 1, at + 1
    while pos <= #text and pos - at <= 16000 do
        local c = text:sub(pos, pos)
        if c == "\\" then pos = pos + 1
        elseif c == left then depth = depth + 1
        elseif c == right then depth = depth - 1; if depth == 0 then return pos end end
        pos = pos + 1
    end
end
local function link_at(text, at)
    local image = text:sub(at, at) == "!"
    local begin = image and at + 1 or at
    if text:sub(begin, begin) ~= "[" then return end
    local label_end = balanced(text, begin, "[", "]")
    if not label_end or text:sub(label_end + 1, label_end + 1) ~= "(" then return end
    local finish = balanced(text, label_end + 1, "(", ")")
    if finish then return begin + 1, label_end - 1, finish, image end
end
function M.inline(text)
    ---@type B3ed.Span[]
    local spans = array()
    local hidden = {}
    local function emit(value, style)
        if value == "" then return end
        value = value:gsub("\n", " ")
        local last = spans[#spans]
        if last and last.style == style then last.text = last.text .. value
        else spans[#spans + 1] = {text = value, style = style} end
    end
    local parse
    parse = function(first, last, inherited, depth)
        local pos, plain = first, first
        local function flush(at) emit(text:sub(plain, at - 1), inherited) end
        while pos <= last and #spans < 48 and depth < 8 do
            local c, handled = text:sub(pos, pos), false
            if c == "\\" and text:sub(pos + 1, pos + 1):match("%p") then
                flush(pos); emit(text:sub(pos + 1, pos + 1), inherited); pos = pos + 2; handled = true
            elseif c == "`" then
                local width = run(text, pos, c)
                local finish = code_end(text, pos, width)
                if finish and finish + width - 1 <= last then
                    flush(pos)
                    local value = text:sub(pos + width, finish - 1):gsub("\n", " ")
                    if value:sub(1, 1) == " " and value:sub(-1) == " " and value:find("[^ ]") then value = value:sub(2, -2) end
                    emit(value, "code"); hidden[#hidden + 1] = {pos, finish + width - 1}
                    pos = finish + width; handled = true
                else pos = pos + width end
            elseif c == "[" or c == "!" then
                local begin, finish, ending, image = link_at(text, pos)
                if ending and ending <= last then
                    flush(pos)
                    if image then emit("Image: ", "link") end
                    parse(begin, finish, "link", depth + 1)
                    hidden[#hidden + 1] = {finish + 1, ending}
                    pos = ending + 1; handled = true
                else pos = pos + 1 end
            elseif c == "*" or c == "_" or c == "~" then
                local width = math.min(run(text, pos, c), c == "~" and 2 or 3)
                local opening = not whitespace(text:sub(pos + width, pos + width)) and
                    not (c == "_" and word(text:sub(pos - 1, pos - 1)) and word(text:sub(pos + width, pos + width))) and
                    (c ~= "~" or width == 2)
                local next_at, closing = pos + width, nil
                while opening and next_at <= last do
                    local at = text:find(c, next_at, true)
                    if not at or at > last then break end
                    local length = run(text, at, c)
                    local candidate = at + length - width
                    if length >= width and candidate > pos + width and not whitespace(text:sub(candidate - 1, candidate - 1)) and
                        text:sub(at - 1, at - 1) ~= "\\" and
                        not (c == "_" and word(text:sub(at - 1, at - 1)) and word(text:sub(at + length, at + length))) then
                        closing = candidate; break
                    end
                    next_at = at + length
                end
                if closing then
                    flush(pos)
                    local style = c == "~" and "strike" or (width >= 2 and "strong" or "emphasis")
                    if inherited == "link" then style = "link" end
                    parse(pos + width, closing - 1, style, depth + 1)
                    pos = closing + width; handled = true
                else pos = pos + width end
            else pos = pos + 1 end
            if handled then plain = pos end
        end
        emit(text:sub(plain, last), inherited)
    end
    parse(1, #text, "normal", 0)
    return spans, hidden
end
local function cells(line)
    local result, at, start = {}, 1, 1
    while at <= #line do
        local c = line:sub(at, at)
        if c == "\\" then at = at + 2
        elseif c == "`" then
            local width = run(line, at, c); local finish = code_end(line, at, width)
            at = finish and finish + width or at + width
        elseif c == "|" then result[#result + 1] = line:sub(start, at - 1); at = at + 1; start = at
        else at = at + 1 end
    end
    result[#result + 1] = line:sub(start)
    if result[1] and result[1]:match("^%s*$") then table.remove(result, 1) end
    if result[#result] and result[#result]:match("^%s*$") then table.remove(result) end
    for i, value in ipairs(result) do result[i] = value:match("^%s*(.-)%s*$") end
    return result
end
local function table_delimiter(line)
    if not line or not line:find("|", 1, true) then return end
    local values = cells(line)
    if #values < 1 or #values > 12 then return end
    for _, value in ipairs(values) do if not value:match("^:?[%-%-]+:?$") or #(value:gsub(":", "")) < 3 then return end end
    return values
end
function M.parse(text)
    local lines, offset, limited = {}, 0, false
    for line in (text .. "\n"):gmatch("(.-)\n") do
        if #lines >= 8192 then limited = true; break end
        lines[#lines + 1] = {text = line:gsub("\r$", ""), start = offset, finish = offset + #line}
        offset = offset + #line + 1
        if #lines % 64 == 0 then api.task_yield() end
    end
    local blocks, headings, tags, seen_tags = array(), array(), array(), {}
    local span_count, text_bytes, navigation_count = 0, 0, 0
    local function nav(label, group, first, finish, list)
        if navigation_count >= 120 then limited = true; return end
        label = clean(label):gsub("\t", " ")
        if label == "" then return end
        list[#list + 1] = {label = short(label, 240), group = group, source = {start = first, finish = finish}}
        navigation_count = navigation_count + 1
    end
    local function tags_in(value, first, hidden)
        local function visible(at)
            if at > 1 and value:sub(at - 1, at - 1) == "\\" then return false end
            for _, range in ipairs(hidden) do if at >= range[1] and at <= range[2] then return false end end
            return true
        end
        for at, tag in value:gmatch("()#([%w_\128-\255][%w_/%-\128-\255]*)") do
            local before = at == 1 and " " or value:sub(at - 1, at - 1)
            if visible(at) and before:match("[%s(,;]") and not seen_tags[tag] and #tag <= 120 then
                seen_tags[tag] = true; nav("#" .. tag, "Tags", first + at - 1, first + at + #tag, tags)
            end
        end
    end
    local function add(kind, value, first, last, level, raw, table_cells)
        if #blocks >= 128 or span_count >= 700 or text_bytes >= 96000 then limited = true; return end
        local content = clean(value)
        local limit = math.min(16000, 96000 - text_bytes)
        if #content > limit then limited = true; content = short(content, limit) end
        local spans, hidden
        if raw then spans, hidden = array({{text = content}}), {} else spans, hidden = M.inline(content) end
        text_bytes = text_bytes + #content; span_count = span_count + #spans
        local block = {kind = kind, spans = spans, level = level or 1, source = {start = lines[first].start, finish = lines[last].finish}}
        if table_cells then
            block.cells, block.spans = array(), array()
            for _, cell in ipairs(table_cells) do
                if #block.cells >= 12 then limited = true; break end
                local rendered = M.inline(short(clean(cell), 1000))
                if level == 1 then for _, span in ipairs(rendered) do if span.style == "normal" then span.style = "strong" end end end
                block.cells[#block.cells + 1] = rendered; span_count = span_count + #rendered
            end
        end
        blocks[#blocks + 1] = block
        if not raw then
            local original = text:sub(lines[first].start + 1, lines[last].finish)
            local _, excluded = M.inline(original)
            tags_in(original, lines[first].start, excluded)
        end
    end
    local function heading(value)
        local rendered = M.inline(value); local result = {}
        for _, span in ipairs(rendered) do result[#result + 1] = span.text end
        return table.concat(result)
    end
    local function bullet(line)
        local indent, body = line:match("^(%s*)[-+*]%s+(.+)$")
        if not body then indent, body = line:match("^(%s*)%d+[.)]%s+(.+)$") end
        return indent, body
    end
    local i, last_list = 1, false
    while i <= #lines do
        local line = lines[i].text
        local fence = line:match("^ ? ? ?(```+)") or line:match("^ ? ? ?(~~~+)")
        local indent, body = bullet(line)
        if fence then
            local first, code, length = i, {}, 0; i = i + 1
            while i <= #lines do
                local marker = lines[i].text:match("^ ? ? ?([`~]+)%s*$")
                if marker and marker == fence:sub(1, 1):rep(#marker) and #marker >= #fence then break end
                if length < 15000 then code[#code + 1] = lines[i].text; length = length + #lines[i].text + 1 else limited = true end
                i = i + 1; if i % 32 == 0 then api.task_yield() end
            end
            add("code", table.concat(code, "\n"), first, math.min(i, #lines), 1, true); last_list = false
        elseif line:match("^%s*$") then
            -- Пустая строка завершает абзац, но допускает следующий вложенный пункт.
        elseif not last_list and (line:match("^    ") or line:match("^\t")) then
            local first, code = i, {}
            repeat
                code[#code + 1] = lines[i].text:gsub("^    ", ""):gsub("^\t", "")
                i = i + 1
            until not lines[i] or not (lines[i].text:match("^    ") or lines[i].text:match("^\t"))
            i = i - 1; add("code", table.concat(code, "\n"), first, i, 1, true)
        else
            local marks, title = line:match("^ ? ? ?(#+)%s+(.+)$")
            local underline = lines[i + 1] and lines[i + 1].text:match("^ ? ? ?([=-]+)%s*$")
            local delimiter = table_delimiter(lines[i + 1] and lines[i + 1].text)
            if marks and #marks <= 6 then
                title = title:gsub("%s+#+%s*$", "")
                add("heading", title, i, i, #marks); nav(heading(title), "Outline", lines[i].start, lines[i].finish, headings)
            elseif underline and underline == underline:sub(1, 1):rep(#underline) then
                local level = underline:sub(1, 1) == "=" and 1 or 2
                add("heading", line, i, i + 1, level); nav(heading(line), "Outline", lines[i].start, lines[i].finish, headings); i = i + 1
            elseif delimiter and line:find("|", 1, true) and #cells(line) == #delimiter then
                add("table_row", line, i, i, 1, false, cells(line)); i = i + 2
                while lines[i] and lines[i].text:find("|", 1, true) and not lines[i].text:match("^%s*$") do
                    local row = cells(lines[i].text)
                    while #row < #delimiter do row[#row + 1] = "" end
                    while #row > #delimiter do table.remove(row) end
                    add("table_row", lines[i].text, i, i, 2, false, row); i = i + 1
                end
                i = i - 1
            elseif line:match("^%s*%-%-%-+%s*$") or line:match("^%s*%*%*%*+%s*$") or line:match("^%s*___+%s*$") then
                add("rule", "", i, i)
            elseif line:match("^%s*>") then add("quote", line:gsub("^%s*>%s?", ""), i, i)
            elseif body then
                local box, rest = body:match("^%[([ xX])%]%s*(.*)$")
                body = box and ((box == " " and "☐ " or "☑ ") .. rest) or ("• " .. body)
                add("list", body, i, i, math.min(6, (#indent // 2) + 1))
            else
                local first, paragraph, length = i, {line}, #line
                while lines[i + 1] and length < 14000 do
                    local next_line = lines[i + 1].text
                    if next_line:match("^%s*$") or next_line:match("^%s*[#>`~%*%+%-]") or bullet(next_line) or
                        (lines[i + 2] and (lines[i + 2].text:match("^%s*[=-]+%s*$") or table_delimiter(lines[i + 2].text))) then break end
                    i = i + 1; paragraph[#paragraph + 1] = next_line; length = length + #next_line + 1
                end
                add("paragraph", table.concat(paragraph, "\n"), first, i)
            end
            last_list = body ~= nil
        end
        i = i + 1; if i % 32 == 0 then api.task_yield() end
    end
    local navigation = array()
    for _, item in ipairs(headings) do navigation[#navigation + 1] = item end
    table.sort(tags, function(a, b) return a.label < b.label end)
    for _, item in ipairs(tags) do navigation[#navigation + 1] = item end
    if limited then blocks[#blocks + 1] = {kind = "quote", spans = array({{text = "Preview shortened: document exceeds display limits."}})} end
    return {blocks = blocks, navigation = navigation}
end
function M.cached(ctx)
    clock = clock + 1
    local entry = cache[ctx.buffer]
    if entry and entry.version == ctx.version and entry.path == ctx.path then entry.used = clock; return entry.value end
    local value = M.parse(ctx.text)
    -- Отменённая старая задача не заменяет результат более новой версии.
    entry = cache[ctx.buffer]
    if not entry or entry.version <= ctx.version then cache[ctx.buffer] = {version = ctx.version, path = ctx.path, value = value, used = clock} end
    local count, oldest, used = 0, nil, math.huge
    for id, item in pairs(cache) do count = count + 1; if item.used < used then oldest, used = id, item.used end end
        if count > 8 and oldest then cache[oldest] = nil end
    return value
end
function M.forget(buffer) cache[buffer] = nil end
return M
