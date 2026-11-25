// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

// Строгая проверка манифеста до регистрации. Ошибка не оставляет частичного пакета.
#include "packages/manifest.hpp"

#include <algorithm>
#include <set>

#include "core/utf8.hpp"

namespace b3ed::packages {
namespace {
bool single_line(std::string_view text, std::size_t limit) {
    return !text.empty() && text.size() <= limit &&
        std::ranges::none_of(text, [](unsigned char c) { return c < 32 || c == 127; });
}
bool identifier(std::string_view text) {
    return single_line(text, 128) && text.front() >= 'a' && text.front() <= 'z' &&
        std::ranges::all_of(text, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '+';
        });
}
bool basename(std::string_view text) {
    return single_line(text, 256) && text != "." && text != ".." &&
        text.find_first_of("/\\:") == std::string_view::npos;
}
bool resource_name(std::string_view text) {
    if (!single_line(text, 512) || text.find_first_of("\\:") != std::string_view::npos) return false;
    while (!text.empty()) {
        const auto slash = text.find('/');
        if (!basename(text.substr(0, slash))) return false;
        if (slash == std::string_view::npos) return true;
        text.remove_prefix(slash + 1);
    }
    return false;
}
Status keys(const json::Object& object, std::initializer_list<std::string_view> allowed) {
    for (const auto& [key, unused] : object)
        if (std::ranges::find(allowed, key) == allowed.end()) return Error{0, "Unknown manifest key: " + key};
    return {};
}
Result<std::string> text_field(const json::Object& object, std::string_view key, std::size_t limit = 256) {
    const auto* value = object.find(key);
    const auto* text = value ? value->as_string() : nullptr;
    if (!text || !single_line(*text, limit)) return Error{0, "Expected a non-empty single-line string: " + std::string(key)};
    return *text;
}
using CheckString = bool (*)(std::string_view);
Result<std::vector<std::string>> strings(const json::Object& object, std::string_view key, CheckString check,
                                         std::size_t limit = 128, bool required = false, bool unique = true) {
    const auto* value = object.find(key);
    if (!value && !required) return std::vector<std::string>{};
    const auto* array = value ? value->as_array() : nullptr;
    if (!array || array->size() > limit || (required && array->empty()))
        return Error{0, "Invalid manifest string array: " + std::string(key)};
    std::set<std::string, std::less<>> seen;
    std::vector<std::string> result;
    for (const auto& item : *array) {
        const auto* text = item.as_string();
        if (!text || !check(*text)) return Error{0, "Invalid manifest value in " + std::string(key)};
        if (unique && !seen.insert(*text).second) return Error{0, "Duplicate manifest value in " + std::string(key) + ": " + *text};
        result.push_back(*text);
    }
    return result;
}
bool extension(std::string_view text) {
    return basename(text) && text.find('.') == std::string_view::npos &&
        std::ranges::none_of(text, [](char c) { return c >= 'A' && c <= 'Z'; });
}
bool argument(std::string_view text) { return text.empty() || single_line(text, 4096); }
Result<LanguageDefinition> language(const json::Value& value) {
    const auto* object = value.as_object();
    if (!object) return Error{0, "Language definition must be an object"};
    const auto fields = keys(*object, {"id", "name", "scope", "extensions", "filenames", "interpreters", "grammar", "highlights", "symbols", "line_comment", "block_comment", "indentation"});
    if (!fields) return fields.error();
    auto id = text_field(*object, "id");
    auto name = text_field(*object, "name");
    auto scope = text_field(*object, "scope");
    auto grammar = text_field(*object, "grammar", 512);
    if (!id) return id.error();
    if (!name) return name.error();
    if (!scope) return scope.error();
    if (!grammar) return grammar.error();
    if (!identifier(*id) || *id == "plain" || !identifier(*scope) || !resource_name(*grammar))
        return Error{0, "Invalid language id, scope or grammar resource: " + *id};
    auto extensions = strings(*object, "extensions", extension);
    auto filenames = strings(*object, "filenames", basename);
    auto interpreters = strings(*object, "interpreters", basename);
    auto highlights = strings(*object, "highlights", resource_name, 16, true);
    auto symbols = strings(*object, "symbols", resource_name, 16);
    if (!extensions) return extensions.error();
    if (!filenames) return filenames.error();
    if (!interpreters) return interpreters.error();
    if (!highlights) return highlights.error();
    if (!symbols) return symbols.error();
    std::string line_comment;
    if (const auto* delimiter = object->find("line_comment")) {
        if (!delimiter->as_string() || delimiter->as_string()->size() > 32 ||
            std::ranges::any_of(*delimiter->as_string(), [](unsigned char c) { return c <= 32 || c == 127; }))
            return Error{0, "line_comment must be a token of at most 32 UTF-8 bytes, or empty"};
        line_comment = *delimiter->as_string();
    }
    auto indentation = IndentSyntax::None;
    if (const auto* rule = object->find("indentation")) {
        const auto* rule_name = rule->as_string();
        if (!rule_name || (*rule_name != "none" && *rule_name != "c_cpp" && *rule_name != "python" &&
                           *rule_name != "markdown" && *rule_name != "java" && *rule_name != "xml"))
            return Error{0, "indentation must be none, c_cpp, python, markdown, java or xml"};
        if (*rule_name == "c_cpp") indentation = IndentSyntax::Cpp;
        if (*rule_name == "python") indentation = IndentSyntax::Python;
        if (*rule_name == "markdown") indentation = IndentSyntax::Markdown;
        if (*rule_name == "java") indentation = IndentSyntax::Java;
        if (*rule_name == "xml") indentation = IndentSyntax::Xml;
    }
    BlockComment block_comment;
    if (const auto* delimiters = object->find("block_comment")) {
        const auto* pair = delimiters->as_array();
        if (!pair || pair->size() != 2) return Error{0, "block_comment must contain two nonempty tokens"};
        for (const auto& token : *pair) {
            const auto* s = token.as_string();
            if (!s || s->empty() || s->size() > 32 ||
                std::ranges::any_of(*s, [](unsigned char c) { return c <= 32 || c == 127; }))
                return Error{0, "block_comment tokens must contain 1-32 UTF-8 bytes without whitespace"};
        }
        block_comment = {*(*pair)[0].as_string(), *(*pair)[1].as_string()};
    }
    return LanguageDefinition{std::move(*id), std::move(*name), std::move(*scope), std::move(*extensions),
        std::move(*filenames), std::move(*interpreters), std::move(*grammar), std::move(*highlights), std::move(line_comment), indentation, std::move(block_comment), std::move(*symbols),};
}
Result<LanguageServer> server(const json::Value& value, const std::set<std::string, std::less<>>& languages) {
    const auto* object = value.as_object();
    if (!object) return Error{0, "Language server must be an object"};
    const auto fields = keys(*object, {"name", "languages", "command", "root_markers", "language_ids", "initialization_options"});
    if (!fields) return fields.error();
    auto name = text_field(*object, "name");
    if (!name) return name.error();
    if (!identifier(*name)) return Error{0, "Invalid language server name: " + *name};
    auto supported = strings(*object, "languages", identifier, 32, true);
    auto command = strings(*object, "command", argument, 32, true, false);
    auto markers = strings(*object, "root_markers", resource_name);
    if (!supported) return supported.error();
    if (!command) return command.error();
    if (!markers) return markers.error();
    if (command->front().empty()) return Error{0, "Language server executable must not be empty"};
    for (const auto& id : *supported)
        if (!languages.contains(id)) return Error{0, "Language server references a language outside its package: " + id};
    LanguageServer result{.name = std::move(*name), .languages = std::move(*supported),
        .command = std::move(*command), .root_markers = std::move(*markers),};
    if (const auto* options = object->find("initialization_options")) result.initialization_options = *options;
    if (const auto* ids = object->find("language_ids")) {
        if (!ids->as_object()) return Error{0, "language_ids must be an object"};
        for (const auto& [ours, theirs] : *ids->as_object()) {
            if (std::ranges::find(result.languages, ours) == result.languages.end() || !theirs.as_string() ||
                !basename(*theirs.as_string())) return Error{0, "Invalid protocol language id: " + ours};
            result.language_ids.emplace_back(ours, *theirs.as_string());
        }
    }
    return result;
}
}  // namespace
Result<Manifest> parse_manifest(std::string_view text) {
    if (text.size() > std::size_t{256} * 1024 || !utf8::is_valid(text))
        return Error{0, "Package manifest must be UTF-8 and no larger than 256 KiB"};
    const auto root = json::parse(text, {.max_depth = 32});
    if (!root) return root.error();
    const auto* object = root->as_object();
    if (!object) return Error{0, "Package manifest must be an object"};
    const auto fields = keys(*object, {"schema_version", "id", "name", "languages", "language_servers"});
    if (!fields) return fields.error();
    const auto* version = object->find("schema_version");
    if (!version || !version->is_integer() || version->as_integer() != 1)
        return Error{0, "Unsupported package schema_version (expected integer 1)"};
    auto id = text_field(*object, "id");
    auto name = text_field(*object, "name");
    if (!id) return id.error();
    if (!name) return name.error();
    if (!identifier(*id)) return Error{0, "Invalid package id: " + *id};
    const auto* entries = object->find("languages");
    const auto* definitions = entries ? entries->as_array() : nullptr;
    if (!definitions || definitions->empty() || definitions->size() > 32)
        return Error{0, "languages must contain 1 to 32 definitions"};
    Manifest result{std::move(*id), std::move(*name), {}, {}};
    std::set<std::string, std::less<>> language_ids;
    for (const auto& entry : *definitions) {
        auto parsed = language(entry);
        if (!parsed) return parsed.error();
        if (!language_ids.insert(parsed->id).second) return Error{0, "Duplicate language id: " + parsed->id};
        result.languages.push_back(std::move(*parsed));
    }
    if (const auto* servers = object->find("language_servers")) {
        const auto* array = servers->as_array();
        if (!array || array->size() > 16) return Error{0, "language_servers must contain at most 16 definitions"};
        std::set<std::string, std::less<>> names;
        for (const auto& entry : *array) {
            auto parsed = server(entry, language_ids);
            if (!parsed) return parsed.error();
            if (!names.insert(parsed->name).second) return Error{0, "Duplicate language server name: " + parsed->name};
            result.language_servers.push_back(std::move(*parsed));
        }
    }
    return result;
}
}  // namespace b3ed::packages
