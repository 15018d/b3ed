// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "plugins/runtime.hpp"

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include <chrono>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <utility>

#include "core/utf8.hpp"
#include "platform/fs.hpp"
#include "plugins/quick_pick.hpp"
#include "plugins/panels.hpp"
#include "plugins/decorations.hpp"
#include "plugins/tasks.hpp"
#include "plugins/file_io.hpp"
#include "plugins/file_write.hpp"
#include "plugins/process_io.hpp"
#include "plugins/http_io.hpp"
#include "plugins/features.hpp"
#include <limits>

namespace b3ed::plugins {
// luaL_error — штатный variadic C API Lua; сборка Lua как C++ сохраняет RAII при ошибке.
// NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
namespace {
constexpr std::size_t kMemory = std::size_t{16} << 20U;
constexpr std::size_t kText = std::size_t{1} << 20U;
constexpr std::size_t kJsonDepth = 16;
constexpr std::size_t kJsonNodes = 4096;
constexpr std::size_t kJsonKey = 256;
using Clock = std::chrono::steady_clock;
enum class JsonTableKind { Inferred, Array, Object };
json::Value failure(std::string message, bool fatal = false) {
    if (message.size() > 32768 || !utf8::is_valid(message)) message = "Plugin returned an invalid or oversized error message";
    json::Object result;
    result.set("ok", false);
    result.set("error", std::move(message));
    result.set("fatal", fatal);
    return result;
}
bool module_name(std::string_view name) {
    if (name.empty() || name.size() > 128) return false;
    bool first = true;
    for (const char c : name) {
        if (c == '.') { if (first) return false; first = true; continue; }
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
        const bool digit = !first && c >= '0' && c <= '9';
        if (!letter && !digit) return false;
        first = false;
    }
    return !first;
}
}  // namespace
struct Runtime::Impl {
    Manifest manifest;
    lua_State* state = nullptr;
    std::size_t memory = 0;
    bool memory_failed = false;
    bool timed_out = false;
    bool activating = false;
    bool loaded = false;
    Clock::time_point deadline;
    std::map<std::string, int, std::less<>> commands;
    std::map<std::string, int, std::less<>> events;
    std::map<std::string, int, std::less<>> modules;
    int json_types = LUA_NOREF;  // слабые ключи: тип таблицы не удерживает её после GC
    std::set<std::string> loading;
    std::size_t module_bytes = 0;
    std::size_t effect_bytes = 0;
    std::size_t conversion_bytes = 0;
    json::Array effects;
    std::map<std::int64_t, int> callbacks;
    std::vector<std::int64_t> created_callbacks;
    std::int64_t next_callback = 0;
    struct Task {
        std::pair<std::int64_t, std::string> key;
        int reference = LUA_NOREF;
        lua_State* thread = nullptr;
        bool started = false;
        std::optional<std::size_t> read_limit;
        bool write_result = false;
        std::optional<std::size_t> process_limit;
        std::optional<std::size_t> http_limit;
        json::Value context;
    };
    std::map<std::int64_t, Task> tasks;
    std::map<std::pair<std::int64_t, std::string>, std::int64_t> active_tasks;
    std::vector<std::int64_t> created_tasks;
    std::int64_t next_task = 0;
    const json::Value* invocation_context = nullptr;
    bool task_running = false;
    Clock::time_point task_slice;
    std::chrono::milliseconds task_wait{0};
    std::optional<json::Value> task_read;
    std::optional<json::Value> task_write;
    std::optional<json::Value> task_process;
    std::optional<json::Value> task_http;
    const json::Value* file_result = nullptr;
    json::Value task_value;

    static Impl& self(lua_State* lua) { return **static_cast<Impl**>(lua_getextraspace(lua)); }
    // Lua требует realloc-совместимый аллокатор; владелец всех блоков — lua_State.
    // NOLINTBEGIN(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
    static void* allocate(void* data, void* pointer, std::size_t old_size, std::size_t size) {
        auto& runtime = *static_cast<Impl*>(data);
        if (!pointer) old_size = 0;  // Lua передаёт тег типа при первой аллокации.
        if (size == 0) { std::free(pointer); runtime.memory -= old_size; return nullptr; }
        if (size > kMemory - (runtime.memory - old_size)) { runtime.memory_failed = true; return nullptr; }
        void* result = std::realloc(pointer, size);
        if (result) runtime.memory = runtime.memory - old_size + size;
        else runtime.memory_failed = true;
        return result;
    }
    // NOLINTEND(cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc)
    static void hook(lua_State* lua, lua_Debug* debug) {
        (void)debug;
        auto& runtime = self(lua);
        if (runtime.task_running && Clock::now() >= runtime.task_slice && lua_isyieldable(lua)) {
            lua_yield(lua, 0);
            return;
        }
        if (Clock::now() >= runtime.deadline) {
            runtime.timed_out = true;
            luaL_error(lua, "Plugin exceeded its execution budget");
        }
    }
    static std::string string(lua_State* lua, int index) {
        if (lua_type(lua, index) != LUA_TSTRING) luaL_error(lua, "Expected a UTF-8 string");
        std::size_t size = 0;
        const char* data = lua_tolstring(lua, index, &size);
        if (size > kText || !utf8::is_valid(std::string_view(data, size))) luaL_error(lua, "String is too large or is not UTF-8");
        return std::string(data, size);
    }
    void mark_json_table(lua_State* lua, int index, JsonTableKind kind) const {
        index = lua_absindex(lua, index);
        lua_rawgeti(lua, LUA_REGISTRYINDEX, json_types);
        lua_pushvalue(lua, index); lua_pushinteger(lua, static_cast<lua_Integer>(kind)); lua_rawset(lua, -3);
        lua_pop(lua, 1);
    }
    JsonTableKind json_table_kind(lua_State* lua, int index) const {
        index = lua_absindex(lua, index);
        lua_rawgeti(lua, LUA_REGISTRYINDEX, json_types);
        lua_pushvalue(lua, index); lua_rawget(lua, -2);
        const auto kind = static_cast<JsonTableKind>(lua_tointeger(lua, -1));
        lua_pop(lua, 2); return kind;
    }
    void push(lua_State* lua, const json::Value& value) {
        if (value.is_null()) { lua_pushlightuserdata(lua, this); }
        else if (const auto boolean = value.as_bool()) { lua_pushboolean(lua, *boolean); }
        else if (const auto integer = value.is_integer() ? value.as_integer() : std::nullopt) { lua_pushinteger(lua, static_cast<lua_Integer>(*integer)); }
        else if (const auto number = value.as_number()) { lua_pushnumber(lua, *number); }
        else if (const auto* text = value.as_string()) { lua_pushlstring(lua, text->data(), text->size()); }
        else if (const auto* array = value.as_array()) {
            lua_createtable(lua, static_cast<int>(array->size()), 0);
            mark_json_table(lua, -1, JsonTableKind::Array);
            lua_Integer index = 0;
            for (const auto& item : *array) { push(lua, item); lua_rawseti(lua, -2, ++index); }
        } else if (const auto* object = value.as_object()) {
            lua_createtable(lua, 0, static_cast<int>(object->size()));
            mark_json_table(lua, -1, JsonTableKind::Object);
            for (const auto& [key, item] : *object) { lua_pushlstring(lua, key.data(), key.size()); push(lua, item); lua_rawset(lua, -3); }
        }
    }
    json::Value json_value(lua_State* lua, int index, std::size_t depth, std::size_t& nodes,
                           std::set<const void*>& ancestors, JsonTableKind requested = JsonTableKind::Inferred) {
        if (depth > kJsonDepth || ++nodes > kJsonNodes) luaL_error(lua, "JSON value is too complex");
        index = lua_absindex(lua, index);
        switch (lua_type(lua, index)) {
            case LUA_TNIL: return {};
            case LUA_TBOOLEAN: return lua_toboolean(lua, index) != 0;
            case LUA_TSTRING: {
                std::size_t bytes = 0;
                lua_tolstring(lua, index, &bytes);
                conversion_bytes += bytes;
                if (conversion_bytes > kText) luaL_error(lua, "JSON string data exceeded 1 MiB");
                return string(lua, index);
            }
            case LUA_TLIGHTUSERDATA:
                if (lua_touserdata(lua, index) == this) return {};
                break;
            case LUA_TNUMBER:
                if (lua_isinteger(lua, index)) return static_cast<std::int64_t>(lua_tointeger(lua, index));
                if (std::isfinite(lua_tonumber(lua, index))) return lua_tonumber(lua, index);
                break;
            case LUA_TTABLE: {
                const void* identity = lua_topointer(lua, index);
                if (!ancestors.insert(identity).second) luaL_error(lua, "Cyclic JSON table");
                const std::size_t length = lua_rawlen(lua, index);
                if (length > kJsonNodes) luaL_error(lua, "JSON array is too large");
                const auto kind = requested == JsonTableKind::Inferred ? json_table_kind(lua, index) : requested;
                const bool is_array = kind == JsonTableKind::Array || (kind == JsonTableKind::Inferred && length > 0);
                json::Object object;
                json::Array array;
                std::size_t count = 0;
                lua_pushnil(lua);
                while (lua_next(lua, index)) {
                    ++count;
                    if (is_array) {
                        if (!lua_isinteger(lua, -2) || lua_tointeger(lua, -2) < 1 ||
                            std::cmp_greater(lua_tointeger(lua, -2), length)) luaL_error(lua, "Mixed JSON array/object table");
                    } else {
                        const auto key = string(lua, -2);
                        conversion_bytes += key.size();
                        if (key.size() > kJsonKey || conversion_bytes > kText) luaL_error(lua, "JSON object keys exceeded their size limit");
                        object.set(key, json_value(lua, -1, depth + 1, nodes, ancestors));
                    }
                    lua_pop(lua, 1);
                }
                if (is_array) {
                    if (count != length) luaL_error(lua, "Sparse JSON array");
                    for (std::size_t i = 1; i <= length; ++i) {
                        lua_rawgeti(lua, index, static_cast<lua_Integer>(i));
                        array.push_back(json_value(lua, -1, depth + 1, nodes, ancestors));
                        lua_pop(lua, 1);
                    }
                }
                ancestors.erase(identity);
                return is_array ? json::Value(std::move(array)) : json::Value(std::move(object));
            }
            default: break;
        }
        luaL_error(lua, "Unsupported JSON value");
        return {};
    }
    static int json_encode(lua_State* lua) {
        auto& runtime = self(lua); runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        const auto value = runtime.json_value(lua, 1, 0, nodes, ancestors);
        const auto text = json::write(value, {.indent = 0});
        if (text.size() > kText) return luaL_error(lua, "Encoded JSON exceeds 1 MiB");
        lua_pushlstring(lua, text.data(), text.size()); return 1;
    }
    static int json_type(lua_State* lua) {
        auto& runtime = self(lua);
        const char* name = nullptr;
        switch (lua_type(lua, 1)) {
            case LUA_TNIL: name = "null"; break;
            case LUA_TLIGHTUSERDATA: if (lua_touserdata(lua, 1) == &runtime) name = "null"; break;
            case LUA_TBOOLEAN: name = "boolean"; break;
            case LUA_TNUMBER: name = "number"; break;
            case LUA_TSTRING: name = "string"; break;
            case LUA_TTABLE: {
                const auto kind = runtime.json_table_kind(lua, 1);
                name = kind == JsonTableKind::Array || (kind == JsonTableKind::Inferred && lua_rawlen(lua, 1) > 0) ? "array" : "object";
                break;
            }
            default: break;
        }
        lua_pushstring(lua, name); return 1;
    }
    static const char* json_shape_error(const json::Value& value, std::size_t depth) {
        if (depth > kJsonDepth) return "JSON nesting exceeds depth 16";
        if (const auto* object = value.as_object()) {
            for (const auto& [key, item] : *object) {
                if (key.size() > kJsonKey) return "JSON object keys exceed 256 bytes";
                if (const auto* error = json_shape_error(item, depth + 1)) return error;
            }
        } else if (const auto* array = value.as_array()) {
            for (const auto& item : *array) if (const auto* error = json_shape_error(item, depth + 1)) return error;
        }
        return nullptr;
    }
    static int json_decode(lua_State* lua) {
        auto& runtime = self(lua);
        const auto text = string(lua, 1);
        const auto value = json::parse(text, {.allow_comments = false, .allow_trailing_commas = false,
            .max_depth = kJsonDepth + 1, .max_nodes = kJsonNodes, .reject_duplicate_keys = true,});
        if (!value) return luaL_error(lua, "Invalid JSON: %s", value.error().message.c_str());
        if (const auto* error = json_shape_error(*value, 0)) return luaL_error(lua, "%s", error);
        runtime.push(lua, *value); return 1;
    }
    static int json_table(lua_State* lua) {
        auto& runtime = self(lua);
        const auto kind = static_cast<JsonTableKind>(lua_tointeger(lua, lua_upvalueindex(1)));
        if (lua_isnoneornil(lua, 1)) { lua_settop(lua, 0); lua_newtable(lua); }
        luaL_checktype(lua, 1, LUA_TTABLE);
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        // Сначала валидация: пойманная ошибка не меняет ранее выбранный тип таблицы.
        runtime.json_value(lua, 1, 0, nodes, ancestors, kind);
        runtime.mark_json_table(lua, 1, kind);
        lua_pushvalue(lua, 1); return 1;
    }
    static int list_features(lua_State* lua) {
        json::Array result;
        const auto supported = available_features(); result.reserve(supported.size());
        for (const auto& feature : supported) result.emplace_back(std::string(feature.id));
        self(lua).push(lua, json::Value(std::move(result))); return 1;
    }
    static int query_feature(lua_State* lua) {
        const auto id = string(lua, 1);
        if (!feature_id_ok(id)) return luaL_error(lua, "Expected an API feature id (up to 80 lowercase ASCII bytes)");
        lua_pushboolean(lua, has_feature(id)); return 1;
    }
    void effect(lua_State* lua, json::Object value) {
        if (task_running) luaL_error(lua, "Task work cannot request editor actions");
        if (activating && value.find("type") && *value.find("type")->as_string() != "log")
            luaL_error(lua, "Activation can register handlers and log; editor actions belong in a command or event");
        const auto type = *value.find("type")->as_string();
        const auto ui_kind = [](std::string_view name) {
            if (name == "quick_pick") return 1;
            if (name == "panel" || name == "close_panel" || name == "form") return 2;
            if (name == "decorations" || name == "clear_decorations") return 3;
            if (name == "start_task") return 4;
            return 0;
        };
        for (const auto& existing : effects) {
            const auto other = *existing.find("type")->as_string();
            if ((ui_kind(type) != 0 && ((ui_kind(other) != 0 && ui_kind(type) != ui_kind(other)) || other == "edit" || other == "command")) ||
                (ui_kind(other) != 0 && (type == "edit" || type == "command")))
                luaL_error(lua, "UI requests cannot be combined with edits, commands or another UI kind");
        }
        effect_bytes += json::write(value, {.indent = 0}).size();
        if (effects.size() >= 64 || effect_bytes > 2 * kText) luaL_error(lua, "Too many plugin effects");
        effects.emplace_back(std::move(value));
    }
    static int register_handler(lua_State* lua) {
        auto& runtime = self(lua);
        if (!runtime.activating) return luaL_error(lua, "Handlers can only be registered during activation");
        const auto name = string(lua, 1);
        luaL_checktype(lua, 2, LUA_TFUNCTION);
        const bool command = lua_toboolean(lua, lua_upvalueindex(1)) != 0;
        const bool declared = command ? std::ranges::find(runtime.manifest.commands, name, &Command::name) != runtime.manifest.commands.end()
                                      : std::ranges::find(runtime.manifest.events, name) != runtime.manifest.events.end();
        if (!declared) return luaL_error(lua, "Handler is not declared in plugin.json");
        auto& handlers = command ? runtime.commands : runtime.events;
        if (handlers.contains(name)) return luaL_error(lua, "Handler is already registered");
        lua_pushvalue(lua, 2);
        handlers.emplace(name, luaL_ref(lua, LUA_REGISTRYINDEX));
        return 0;
    }
    static int emit(lua_State* lua) {
        auto& runtime = self(lua);
        const auto* type = lua_tostring(lua, lua_upvalueindex(1));
        runtime.conversion_bytes = 0;
        json::Object effect;
        effect.set("type", type);
        if (std::string_view(type) == "edit") {
            std::set<const void*> ancestors;
            std::size_t nodes = 0;
            auto value = runtime.json_value(lua, 1, 0, nodes, ancestors);
            if (!value.as_array() || value.as_array()->size() > 128) return luaL_error(lua, "edit expects 1 to 128 edits");
            effect.set("edits", std::move(value));
        } else if (std::string_view(type) == "command") {
            effect.set("name", string(lua, 1));
            json::Value args = json::Object{};
            if (!lua_isnoneornil(lua, 2)) {
                std::set<const void*> ancestors;
                std::size_t nodes = 0;
                args = runtime.json_value(lua, 2, 0, nodes, ancestors);
                if (!args.as_object()) return luaL_error(lua, "Command arguments must be an object");
            }
            effect.set("args", std::move(args));
        } else {
            auto text = string(lua, 1);
            if (text.size() > 32768) return luaL_error(lua, "Message is too long");
            effect.set("text", std::move(text));
        }
        runtime.effect(lua, std::move(effect));
        return 0;
    }
    static int panel(lua_State* lua) {
        auto& runtime = self(lua);
        const auto mode = lua_tointeger(lua, lua_upvalueindex(1));
        const bool close = mode == 1;
        runtime.conversion_bytes = 0;
        json::Value options;
        if (close) { json::Object object; object.set("id", string(lua, 1)); options = std::move(object); }
        else {
            std::set<const void*> ancestors; std::size_t nodes = 0;
            options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        }
        const auto validated = parse_panel(options, close, mode == 2);
        if (!validated) return luaL_error(lua, "%s", validated.error().message.c_str());
        const char* type = close ? "close_panel" : "panel";
        if (validated->form) {
            runtime.task_buffer(lua, false);
            for (const auto& action : validated->form->actions)
                if (std::ranges::find(runtime.manifest.commands, action.command, &Command::name) == runtime.manifest.commands.end())
                    return luaL_error(lua, "Form action must name a declared local command");
            type = "form";
        }
        json::Object effect; effect.set("type", type); effect.set("options", std::move(options));
        runtime.effect(lua, std::move(effect)); return 0;
    }
    static int decorations(lua_State* lua) {
        auto& runtime = self(lua);
        const bool clear = lua_toboolean(lua, lua_upvalueindex(1)) != 0;
        runtime.conversion_bytes = 0;
        json::Value options;
        if (clear) { json::Object object; object.set("id", string(lua, 1)); options = std::move(object); }
        else {
            std::set<const void*> ancestors; std::size_t nodes = 0;
            options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        }
        const auto validated = parse_decorations(options, clear);
        if (!validated) return luaL_error(lua, "%s", validated.error().message.c_str());
        json::Object effect; effect.set("type", clear ? "clear_decorations" : "decorations"); effect.set("options", std::move(options));
        runtime.effect(lua, std::move(effect)); return 0;
    }
    std::int64_t task_buffer(lua_State* lua, bool closing_allowed) const {
        const auto* id = invocation_context ? invocation_context->find("buffer") : nullptr;
        const auto* closed = invocation_context ? invocation_context->find("closed") : nullptr;
        const auto buffer = id && id->is_integer() ? id->as_integer().value_or(0) : 0;
        if (buffer <= 0 ||
            (!closing_allowed && closed && closed->as_bool() == true)) luaL_error(lua, "Tasks require an open source document");
        return buffer;
    }
    static int start_task(lua_State* lua) {
        auto& runtime = self(lua);
        if (runtime.task_running) return luaL_error(lua, "Task work cannot start other tasks");
        const auto buffer = runtime.task_buffer(lua, false);
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        const auto options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        const auto* id = options.find("id");
        if (!options.as_object() || options.as_object()->size() != 1 || !id || !id->as_string() || !task_id_ok(*id->as_string()))
            return luaL_error(lua, "start_task expects an id and two functions");
        luaL_checktype(lua, 2, LUA_TFUNCTION); luaL_checktype(lua, 3, LUA_TFUNCTION);
        if (runtime.created_tasks.size() >= 4 || runtime.next_task == std::numeric_limits<std::int64_t>::max())
            return luaL_error(lua, "Too many task requests; at most four starts per invocation");
        const auto token = ++runtime.next_task;
        json::Object effect; effect.set("type", "start_task"); effect.set("id", *id->as_string()); effect.set("token", token);
        runtime.effect(lua, std::move(effect));
        // Один registry-корень удерживает и callback, и поток. Ошибка до luaL_ref
        // оставляет только обычные объекты стека, которые уберёт GC.
        lua_createtable(lua, 0, 2);
        lua_pushvalue(lua, 3); lua_setfield(lua, -2, "callback");
        auto* thread = lua_newthread(lua);
        lua_pushvalue(lua, 2); lua_xmove(lua, thread, 1);
        runtime.push(thread, *runtime.invocation_context);
        lua_setfield(lua, -2, "thread");
        const auto reference = luaL_ref(lua, LUA_REGISTRYINDEX);
        runtime.tasks.emplace(token, Task{{buffer, *id->as_string()}, reference, thread, false, std::nullopt, false, std::nullopt, std::nullopt, *runtime.invocation_context});
        runtime.created_tasks.push_back(token);
        return 0;
    }
    static int cancel_task(lua_State* lua) {
        auto& runtime = self(lua);
        runtime.task_buffer(lua, true);
        const auto id = string(lua, 1);
        if (!task_id_ok(id)) return luaL_error(lua, "Invalid task id");
        json::Object effect; effect.set("type", "cancel_task"); effect.set("id", id);
        runtime.effect(lua, std::move(effect)); return 0;
    }
    static int task_yield(lua_State* lua) {
        if (!self(lua).task_running) return luaL_error(lua, "task_yield is only available in task work");
        return lua_yield(lua, 0);
    }
    static int task_sleep(lua_State* lua) {
        auto& runtime = self(lua);
        if (!runtime.task_running) return luaL_error(lua, "task_sleep is only available in task work");
        if (!lua_isinteger(lua, 1)) return luaL_error(lua, "task_sleep expects integer milliseconds");
        const auto duration = lua_tointeger(lua, 1);
        if (duration < 1 || duration > TaskSchedule::kLifetime.count())
            return luaL_error(lua, "task_sleep expects 1 to 30000 milliseconds");
        if (!lua_isyieldable(lua)) return luaL_error(lua, "task_sleep cannot yield across this C call");
        runtime.task_wait = std::chrono::milliseconds{duration};
        return lua_yield(lua, 0);
    }
    static int io_continue(lua_State* lua, int status, lua_KContext context) {
        (void)status; (void)context;
        auto& runtime = self(lua);
        if (!runtime.file_result) return luaL_error(lua, "Missing task I/O response");
        // Аллокации Lua выполняются внутри защищённого lua_resume, а не до него.
        runtime.push(lua, *runtime.file_result);
        return 1;
    }
    static int read_file(lua_State* lua) {
        auto& runtime = self(lua);
        if (!runtime.task_running) return luaL_error(lua, "read_text_file is only available in task work");
        if (!lua_isyieldable(lua)) return luaL_error(lua, "read_text_file cannot yield across this C call");
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        const auto options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        const auto request = parse_read_request(options);
        if (!request) return luaL_error(lua, "%s", request.error().message.c_str());
        runtime.task_read = read_request_value(*request);
        return lua_yieldk(lua, 0, 0, io_continue);
    }
    static int write_file(lua_State* lua) {
        auto& runtime = self(lua);
        if (!runtime.task_running) return luaL_error(lua, "File write is only available in task work");
        if (!lua_isyieldable(lua)) return luaL_error(lua, "File write cannot yield across this C call");
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        const auto options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        const auto request = parse_write_request(options, lua_toboolean(lua, lua_upvalueindex(1)) != 0);
        if (!request) return luaL_error(lua, "%s", request.error().message.c_str());
        runtime.task_write = write_operation_value(*request);
        return lua_yieldk(lua, 0, 0, io_continue);
    }
    static int run_process(lua_State* lua) {
        auto& runtime = self(lua);
        if (!runtime.task_running) return luaL_error(lua, "run_process is only available in task work");
        if (!lua_isyieldable(lua)) return luaL_error(lua, "run_process cannot yield across this C call");
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        const auto options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        const auto request = parse_process_request(options);
        if (!request) return luaL_error(lua, "%s", request.error().message.c_str());
        runtime.task_process = process_request_value(*request);
        return lua_yieldk(lua, 0, 0, io_continue);
    }
    static int http_request(lua_State* lua) {
        auto& runtime = self(lua);
        if (!runtime.task_running) return luaL_error(lua, "http_request is only available in task work");
        if (!lua_isyieldable(lua)) return luaL_error(lua, "http_request cannot yield across this C call");
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        const auto options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        const auto request = parse_http_request(options);
        if (!request) return luaL_error(lua, "%s", request.error().message.c_str());
        runtime.task_http = http_request_value(*request);
        return lua_yieldk(lua, 0, 0, io_continue);
    }
    void release_task(std::int64_t token) {
        const auto found = tasks.find(token);
        if (found == tasks.end()) return;
        const auto active = active_tasks.find(found->second.key);
        if (active != active_tasks.end() && active->second == token) active_tasks.erase(active);
        luaL_unref(state, LUA_REGISTRYINDEX, found->second.reference);
        tasks.erase(found);
    }
    Status commit_tasks() {
        auto next = active_tasks;
        const auto* buffer = invocation_context ? invocation_context->find("buffer") : nullptr;
        for (const auto& effect : effects) {
            const auto* type = effect.find("type");
            if (!type || !type->as_string() || (*type->as_string() != "start_task" && *type->as_string() != "cancel_task")) continue;
            const auto key = std::pair{buffer ? buffer->as_integer().value_or(0) : 0, *effect.find("id")->as_string()};
            if (*type->as_string() == "cancel_task") next.erase(key);
            else next[key] = effect.find("token")->as_integer().value_or(0);
        }
        if (next.size() > 4) return Error{0, "Plugin can own at most four tasks"};
        std::vector<std::int64_t> obsolete;
        for (const auto& [token, task] : tasks) {
            const auto found = next.find(task.key);
            if (found == next.end() || found->second != token) obsolete.push_back(token);
        }
        for (const auto token : obsolete) release_task(token);
        active_tasks = std::move(next);
        return {};
    }
    json::Value finish_invocation(int status) {
        std::string error;
        bool failed = status != LUA_OK || timed_out || memory_failed;
        if (!failed) {
            const auto committed = commit_tasks();
            if (!committed) { failed = true; error = committed.error().message; }
        } else {
            const char* message = lua_tostring(state, -1);
            error = message ? message : "Plugin execution failed";
        }
        if (failed) {
            if (error.empty()) error = "Plugin execution failed";
            for (const auto token : created_callbacks) release_callback(token);
            for (const auto token : created_tasks) release_task(token);
            return failure(std::move(error), timed_out || memory_failed || status == LUA_ERRMEM || !loaded);
        }
        json::Object result; result.set("ok", true); result.set("effects", std::move(effects)); return result;
    }
    static int capture_task_value(lua_State* lua) {
        auto& runtime = self(lua);
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors; std::size_t nodes = 0;
        runtime.task_value = lua_isnil(lua, 1) ? json::Value{} : runtime.json_value(lua, 1, 0, nodes, ancestors);
        return 0;
    }
    json::Value call_task(const json::Value& request, bool drop) {
        const auto* id = request.find("token");
        if (!id || !id->is_integer() || id->as_integer().value_or(0) <= 0) return failure("Invalid task token");
        const auto token = id->as_integer().value_or(0);
        if (drop) { release_task(token); return finish_invocation(LUA_OK); }
        const auto found = tasks.find(token);
        if (found == tasks.end()) return failure("Task is unknown or already completed");
        auto* thread = found->second.thread;
        int arguments = found->second.started ? 0 : 1;
        const auto* io_result = request.find("io_result");
        if (found->second.http_limit) {
            if (!io_result || !valid_http_result(*io_result, *found->second.http_limit)) return failure("Missing or invalid HTTP result");
            file_result = io_result; arguments = 0; found->second.http_limit.reset();
        } else if (found->second.process_limit) {
            if (!io_result || !valid_process_result(*io_result, *found->second.process_limit)) return failure("Missing or invalid process result");
            file_result = io_result; arguments = 0; found->second.process_limit.reset();
        } else if (found->second.write_result) {
            if (!io_result || !valid_write_result(*io_result)) return failure("Missing or invalid file write result");
            file_result = io_result; arguments = 0; found->second.write_result = false;
        } else if (found->second.read_limit) {
            if (!io_result || !valid_read_result(*io_result, *found->second.read_limit)) return failure("Missing or invalid file read result");
            file_result = io_result;
            arguments = 0;
            found->second.read_limit.reset();
        } else if (io_result) {
            return failure("Unexpected file read result");
        }
        lua_sethook(thread, hook, LUA_MASKCOUNT, 1000);
        task_slice = Clock::now() + std::chrono::milliseconds(4);
        task_running = true;
        int count = 0;
        const int status = lua_resume(thread, state, arguments, &count);
        task_running = false; found->second.started = true;
        if (status == LUA_YIELD && !timed_out && !memory_failed) {
            json::Object result; result.set("ok", true); result.set("effects", json::Array{}); result.set("task_pending", true);
            if (task_wait.count() > 0) result.set("task_wait_ms", static_cast<std::int64_t>(task_wait.count()));
            if (task_read) {
                found->second.read_limit = static_cast<std::size_t>(task_read->find("max_bytes")->as_integer().value_or(0));
                result.set("task_read_file", std::move(*task_read));
            }
            if (task_write) {
                found->second.write_result = true;
                result.set("task_write_file", std::move(*task_write));
            }
            if (task_process) {
                found->second.process_limit = static_cast<std::size_t>(task_process->find("max_output_bytes")->as_integer().value_or(0));
                result.set("task_run_process", std::move(*task_process));
            }
            if (task_http) {
                found->second.http_limit = static_cast<std::size_t>(task_http->find("max_response_bytes")->as_integer().value_or(0));
                result.set("task_http_request", std::move(*task_http));
            }
            return result;
        }
        if (timed_out || memory_failed || status == LUA_ERRMEM) { release_task(token); return failure("Task exceeded its execution or memory budget", true); }
        json::Object answer;
        std::string error;
        if (status != LUA_OK) {
            const char* message = lua_tostring(thread, -1); error = message && *message ? message : "Task work failed";
        } else if (count > 1) { error = "Task must return at most one JSON value"; }
        else {
            task_value = {};
            lua_pushcfunction(state, capture_task_value);
            if (count == 0) lua_pushnil(state);
            else lua_xmove(thread, state, 1);
            const int converted = lua_pcall(state, 1, 0, 0);
            if (converted != LUA_OK) { const char* message = lua_tostring(state, -1); error = message ? message : "Invalid task result"; }
        }
        if (memory_failed) { release_task(token); return failure("Task exceeded its memory budget", true); }
        answer.set("ok", error.empty());
        if (error.empty()) answer.set("value", std::move(task_value));
        else answer.set("error", error.size() <= 32768 && utf8::is_valid(error) ? std::move(error) : "Invalid task error");
        lua_settop(state, 0);
        lua_rawgeti(state, LUA_REGISTRYINDEX, found->second.reference);
        lua_getfield(state, -1, "callback"); lua_remove(state, -2);
        const auto context = std::move(found->second.context);
        invocation_context = &context;
        release_task(token);  // callback удерживается стеком, завершённый worker уже не нужен
        deadline = Clock::now() + std::chrono::milliseconds(100);
        push(state, invocation_context ? *invocation_context : json::Value(json::Object{}));
        push(state, answer);
        return finish_invocation(lua_pcall(state, 2, 0, 0));
    }
    static int quick_pick(lua_State* lua) {
        auto& runtime = self(lua);
        if (!runtime.callbacks.empty()) return luaL_error(lua, "Plugin already has a pending quick pick");
        if (runtime.next_callback == std::numeric_limits<std::int64_t>::max()) return luaL_error(lua, "UI request ids exhausted; reload plugin");
        luaL_checktype(lua, 2, LUA_TFUNCTION);
        runtime.conversion_bytes = 0;
        std::set<const void*> ancestors;
        std::size_t nodes = 0;
        auto options = runtime.json_value(lua, 1, 0, nodes, ancestors);
        const auto validated = parse_quick_pick(options);
        if (!validated) return luaL_error(lua, "%s", validated.error().message.c_str());
        const auto token = ++runtime.next_callback;
        json::Object effect; effect.set("type", "quick_pick"); effect.set("token", token); effect.set("options", std::move(options));
        runtime.effect(lua, std::move(effect));
        lua_pushvalue(lua, 2);
        runtime.callbacks.emplace(token, luaL_ref(lua, LUA_REGISTRYINDEX));
        runtime.created_callbacks.push_back(token);
        return 0;
    }
    void release_callback(std::int64_t token) {
        const auto found = callbacks.find(token);
        if (found == callbacks.end()) return;
        luaL_unref(state, LUA_REGISTRYINDEX, found->second);
        callbacks.erase(found);
    }
    static int require(lua_State* lua) {
        auto& runtime = self(lua);
        auto name = string(lua, 1);
        if (!module_name(name)) return luaL_error(lua, "Invalid local module name");
        if (const auto found = runtime.modules.find(name); found != runtime.modules.end()) { lua_rawgeti(lua, LUA_REGISTRYINDEX, found->second); return 1; }
        if (runtime.loading.contains(name)) return luaL_error(lua, "Cyclic require");
        std::string path = name;
        std::ranges::replace(path, '.', '/');
        auto source = read_resource(runtime.manifest.root, path + ".lua");
        if (!source) source = read_resource(runtime.manifest.root, path + "/init.lua");
        if (!source) return luaL_error(lua, "%s", source.error().message.c_str());
        runtime.module_bytes += source->size();
        if (runtime.modules.size() + runtime.loading.size() >= 64 || runtime.module_bytes > 4 * kText) return luaL_error(lua, "Module resource budget exceeded");
        runtime.loading.insert(name);
        int status = luaL_loadbufferx(lua, source->data(), source->size(), name.c_str(), "t");
        if (status == LUA_OK) status = lua_pcall(lua, 0, 1, 0);
        runtime.loading.erase(name);
        if (status != LUA_OK) return lua_error(lua);
        if (lua_isnil(lua, -1)) { lua_pop(lua, 1); lua_pushboolean(lua, true); }
        lua_pushvalue(lua, -1);
        runtime.modules.emplace(name, luaL_ref(lua, LUA_REGISTRYINDEX));
        return 1;
    }
    explicit Impl(Manifest input) : manifest(std::move(input)) {
        // Все поля счётчиков должны быть инициализированы до вызова аллокатора.
        state = lua_newstate(allocate, this);  // NOLINT(cppcoreguidelines-prefer-member-initializer)
        if (!state) return;
        *static_cast<Impl**>(lua_getextraspace(state)) = this;
        lua_newtable(state); lua_newtable(state);
        lua_pushliteral(state, "k"); lua_setfield(state, -2, "__mode");
        lua_setmetatable(state, -2); json_types = luaL_ref(state, LUA_REGISTRYINDEX);
        const std::pair<const char*, lua_CFunction> libraries[] = {
            {"_G", luaopen_base}, {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string},
            {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8},
        };
        for (const auto& [name, open] : libraries) {
            luaL_requiref(state, name, open, 1);
            modules.emplace(name, luaL_ref(state, LUA_REGISTRYINDEX));
        }
        for (const auto* name : {"dofile", "loadfile", "load", "collectgarbage", "print"}) { lua_pushnil(state); lua_setglobal(state, name); }
        lua_pushcfunction(state, require); lua_setglobal(state, "require");
        lua_newtable(state);
        lua_pushinteger(state, kApiVersion); lua_setfield(state, -2, "api_version");
        lua_pushcfunction(state, list_features); lua_setfield(state, -2, "features");
        lua_pushcfunction(state, query_feature); lua_setfield(state, -2, "has_feature");
        lua_pushlightuserdata(state, this); lua_setfield(state, -2, "null");
        lua_newtable(state);
        lua_pushcfunction(state, json_encode); lua_setfield(state, -2, "encode");
        lua_pushcfunction(state, json_decode); lua_setfield(state, -2, "decode");
        lua_pushcfunction(state, json_type); lua_setfield(state, -2, "type");
        lua_pushlightuserdata(state, this); lua_setfield(state, -2, "null");
        for (const auto kind : {JsonTableKind::Array, JsonTableKind::Object}) {
            lua_pushinteger(state, static_cast<lua_Integer>(kind)); lua_pushcclosure(state, json_table, 1);
            lua_setfield(state, -2, kind == JsonTableKind::Array ? "array" : "object");
        }
        lua_setfield(state, -2, "json");
        lua_pushcfunction(state, quick_pick); lua_setfield(state, -2, "quick_pick");
        lua_pushcfunction(state, start_task); lua_setfield(state, -2, "start_task");
        lua_pushcfunction(state, cancel_task); lua_setfield(state, -2, "cancel_task");
        lua_pushcfunction(state, task_yield); lua_setfield(state, -2, "task_yield");
        lua_pushcfunction(state, task_sleep); lua_setfield(state, -2, "task_sleep");
        lua_pushcfunction(state, read_file); lua_setfield(state, -2, "read_text_file");
        lua_pushcfunction(state, run_process); lua_setfield(state, -2, "run_process");
        lua_pushcfunction(state, http_request); lua_setfield(state, -2, "http_request");
        for (const bool replace : {false, true}) {
            lua_pushboolean(state, replace); lua_pushcclosure(state, write_file, 1);
            lua_setfield(state, -2, replace ? "replace_text_file" : "create_text_file");
        }
        const char* panel_names[] = {"show_panel", "close_panel", "show_form"};
        for (std::size_t mode = 0; mode < std::size(panel_names); ++mode) {
            lua_pushinteger(state, static_cast<lua_Integer>(mode)); lua_pushcclosure(state, panel, 1);
            lua_setfield(state, -2, panel_names[mode]);
        }
        for (const bool clear : {false, true}) {
            lua_pushboolean(state, clear); lua_pushcclosure(state, decorations, 1);
            lua_setfield(state, -2, clear ? "clear_decorations" : "set_decorations");
        }
        for (const bool command : {false, true}) {
            lua_pushboolean(state, command); lua_pushcclosure(state, register_handler, 1);
            lua_setfield(state, -2, command ? "register_command" : "on");
        }
        for (const auto* type : {"status", "log", "edit", "command"}) {
            lua_pushstring(state, type); lua_pushcclosure(state, emit, 1);
            lua_setfield(state, -2, std::string_view(type) == "command" ? "run_command" : type);
        }
        lua_pushvalue(state, -1);
        modules.emplace("b3ed", luaL_ref(state, LUA_REGISTRYINDEX));
        lua_setglobal(state, "b3ed");
    }
    ~Impl() { if (state) lua_close(state); }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    json::Value call(const json::Value& request) {
        if (!state) return failure("Cannot allocate Lua state", true);
        effects.clear(); effect_bytes = 0; timed_out = false; memory_failed = false;
        created_callbacks.clear();
        created_tasks.clear();
        task_wait = std::chrono::milliseconds{0};
        task_read.reset();
        task_write.reset();
        task_process.reset();
        task_http.reset();
        file_result = nullptr;
        invocation_context = request.find("context");
        deadline = Clock::now() + std::chrono::milliseconds(100);
        lua_settop(state, 0);
        lua_sethook(state, hook, LUA_MASKCOUNT, 1000);
        int status = LUA_OK;
        const auto* method = request.find("method");
        if (!method || !method->as_string()) return failure("Invalid host method");
        const auto& operation = *method->as_string();
        if (operation == "task_step" || operation == "task_drop") return call_task(request, operation == "task_drop");
        if (operation != "activate" && operation != "command" && operation != "event" && operation != "ui_reply" && operation != "ui_drop") return failure("Unknown host method");
        if (*method->as_string() == "activate") {
            if (loaded) return failure("Plugin is already active");
            if (const auto supported = check_required_features(manifest.requires_features); !supported)
                return failure(supported.error().message, true);
            const auto source = read_resource(manifest.root, manifest.entry);
            if (!source) return failure(source.error().message, true);
            activating = true;
            status = luaL_loadbufferx(state, source->data(), source->size(), manifest.entry.c_str(), "t");
            if (status == LUA_OK) status = lua_pcall(state, 0, 0, 0);
            activating = false;
            if (status == LUA_OK && (commands.size() != manifest.commands.size() || events.size() != manifest.events.size()))
                return failure("Plugin did not register every declared handler", true);
            loaded = status == LUA_OK;
        } else {
            if (!loaded) return failure("Plugin is not active", true);
            if (operation == "ui_reply" || operation == "ui_drop") {
                const auto* id = request.find("token");
                if (!id || !id->is_integer() || id->as_integer().value_or(0) <= 0) return failure("Invalid UI callback id");
                const auto token = id->as_integer().value_or(0);
                const auto found = callbacks.find(token);
                if (operation == "ui_drop") {
                    release_callback(token);
                    json::Object result; result.set("ok", true); result.set("effects", json::Array{}); return result;
                }
                if (found == callbacks.end()) return failure("UI callback is unknown or already consumed");
                lua_rawgeti(state, LUA_REGISTRYINDEX, found->second);
                release_callback(token);  // функция удерживается стеком до завершения pcall
            } else {
                const auto* name = request.find("name");
                if (!name || !name->as_string()) return failure("Invalid handler name");
                const auto& handlers = operation == "command" ? commands : events;
                const auto found = handlers.find(*name->as_string());
                if (found == handlers.end()) return failure("Unknown plugin handler");
                lua_rawgeti(state, LUA_REGISTRYINDEX, found->second);
            }
            const auto* context = request.find("context");
            const auto* args = request.find("args");
            push(state, context ? *context : json::Value(json::Object{}));
            push(state, args && !args->is_null() ? *args : json::Value(json::Object{}));
            status = lua_pcall(state, 2, 0, 0);
        }
        return finish_invocation(status);
    }
};
Runtime::Runtime(Manifest manifest) : impl_(std::make_unique<Impl>(std::move(manifest))) {}
Runtime::~Runtime() = default;
json::Value Runtime::call(const json::Value& request) { return impl_->call(request); }

int run_host() {
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    // Чтение ограничено до выделения строки. Вывод Lua не попадает в канал протокола.
    std::unique_ptr<Runtime> runtime;
    std::array<char, 65536> input{};
    for (;;) {
        std::string line;
        bool ended = false;
        for (;;) {
            // getline(char*, n) читает ограниченный блок до разделителя. В отличие
            // от get(char&) не создаёт sentry istream для каждого байта JSON.
            std::cin.getline(input.data(), static_cast<std::streamsize>(input.size()));
            if (std::cin.bad()) return 2;
            const bool full = std::cin.fail() && !std::cin.eof();
            auto count = static_cast<std::size_t>(std::cin.gcount());
            if (full && count != input.size() - 1) return 2;
            // gcount включает извлечённый '\n', но не завершающий NUL буфера.
            if (!std::cin.fail() && !std::cin.eof()) --count;
            if (count > kWireLimit - line.size()) return 2;
            line.append(input.data(), count);
            if (full) { std::cin.clear(std::cin.rdstate() & ~std::ios::failbit); continue; }
            ended = std::cin.eof(); break;
        }
        if (ended && line.empty()) return 0;
        const auto request = json::parse(line, {.max_depth = 32});
        json::Value response;
        if (!request || !request->as_object()) return 2;
        if (!request->find("wire_version") || request->find("wire_version")->as_integer() != 1) return 2;
        if (!runtime) {
            const auto* source = request->find("manifest");
            const auto* root = request->find("root");
            if (!source || !source->as_string() || !root || !root->as_string()) return 2;
            auto manifest = parse_manifest(*source->as_string());
            if (!manifest) { response = failure(manifest.error().message, true); }
            else {
                manifest->root = fs::from_utf8(*root->as_string());
                runtime = std::make_unique<Runtime>(std::move(*manifest));
            }
        }
        if (runtime) response = runtime->call(*request);
        const auto encoded = json::write(response, {.indent = 0});
        if (encoded.size() > kWireLimit) return 2;
        std::cout << encoded << '\n' << std::flush;
        if (!std::cout) return 0;
    }
}
// NOLINTEND(cppcoreguidelines-pro-type-vararg)
}  // namespace b3ed::plugins
