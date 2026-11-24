// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
#include "syntax/embedded.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <map>

#include "syntax/builtin_resources.hpp"
namespace b3ed::syntax {
EmbeddedTree::EmbeddedTree(std::shared_ptr<const Language> lang, TSTree* value)
    : language(std::move(lang)), tree(value) {}
EmbeddedTree::EmbeddedTree(EmbeddedTree&& other) noexcept
    : language(std::move(other.language)), tree(std::exchange(other.tree, nullptr)) {}
EmbeddedTree& EmbeddedTree::operator=(EmbeddedTree&& other) noexcept {
    if (this != &other) {
        if (tree) ts_tree_delete(tree);
        language = std::move(other.language);
        tree = std::exchange(other.tree, nullptr);
    }
    return *this;
}
EmbeddedTree::~EmbeddedTree() {
    if (tree) ts_tree_delete(tree);
}
namespace {
std::shared_ptr<const Language> inline_language() {
    static const auto language = [] {
        const auto resources = builtin_language_resources();
        const auto grammar = resources.grammar("b3ed.markdown", "markdown_inline");
        const auto query = resources.query("b3ed.markdown", "queries/inline.scm");
        B3ED_VERIFY(grammar && query);
        LanguageSpec spec;
        spec.id = "markdown_inline";
        spec.grammar = grammar->factory;
        spec.highlight_queries = {*query};
        return std::make_shared<const Language>(spec);
    }();
    return language;
}
std::shared_ptr<const Language> code_language(std::string name) {
    for (auto& c : name)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    static const std::map<std::string, std::string, std::less<>> aliases{
        {"c++", "cpp"},          {"cc", "cpp"},    {"cxx", "cpp"},    {"h", "c"},
        {"hpp", "cpp"},          {"py", "python"}, {"sh", "bash"},    {"shell", "bash"},
        {"shellscript", "bash"}, {"golang", "go"}, {"jsonc", "json"}, {"makefile", "make"},
        {"mk", "make"},          {"mak", "make"},  {"svg", "xml"},    {"xsd", "xml"},
        {"xsl", "xml"},          {"xslt", "xml"},  {"xhtml", "xml"},  {"fxml", "xml"},
        {"rng", "xml"},
    };
    if (const auto found = aliases.find(name); found != aliases.end()) name = found->second;
    if (name == "markdown" || name == "md")
        return nullptr;  // вложенные Markdown-блоки не рекурсивны
    return Languages::builtin().get(name);
}
TSRange range_of(TSNode node) {
    return {ts_node_start_point(node), ts_node_end_point(node), ts_node_start_byte(node),
            ts_node_end_byte(node),};
}
std::vector<TSRange> content_ranges(TSNode node) {
    std::vector<TSRange> ranges;
    auto range = range_of(node);
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto child = range_of(ts_node_named_child(node, i));
        if (range.start_byte < child.start_byte)
            ranges.push_back(
                {range.start_point, child.start_point, range.start_byte, child.start_byte});
        range.start_byte = child.end_byte;
        range.start_point = child.end_point;
    }
    if (range.start_byte < range.end_byte) ranges.push_back(range);
    return ranges;
}
}  // namespace
std::optional<std::vector<EmbeddedTree>> parse_markdown_embeddings(
    const TSTree* tree, const TextSnapshot& text, const std::function<bool()>& cancelled) {
    std::vector<EmbeddedTree> result;
    // Вторичные деревья ограничены отдельно от основного дерева большого документа.
    constexpr std::size_t kMaxBytes = std::size_t{8} * 1024 * 1024;
    std::size_t bytes = 0;
    const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(),
                                                                        ts_parser_delete);
    auto cursor = ts_tree_cursor_new(ts_tree_root_node(tree));
    bool done = false;
    while (!done && result.size() < 512 && bytes < kMaxBytes) {
        if (cancelled()) {
            ts_tree_cursor_delete(&cursor);
            return std::nullopt;
        }
        const auto node = ts_tree_cursor_current_node(&cursor);
        const std::string_view kind = ts_node_type(node);
        std::shared_ptr<const Language> language;
        std::vector<TSRange> ranges;
        if ((kind == "inline" || kind == "pipe_table_cell") &&
            ts_node_end_byte(node) - ts_node_start_byte(node) <= 1024U * 1024U) {
            language = inline_language();
            ranges = content_ranges(node);
        } else if (kind == "fenced_code_block") {
            TSNode content{};
            std::string name;
            for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
                const auto child = ts_node_named_child(node, i);
                const std::string_view type = ts_node_type(child);
                if (type == "code_fence_content") content = child;
                if (type == "info_string") {
                    const auto info =
                        text.substr(ts_node_start_byte(child),
                                    std::min<std::size_t>(
                                        80, ts_node_end_byte(child) - ts_node_start_byte(child)));
                    name = info.substr(0, info.find_first_of(" \t\r\n"));
                }
            }
            if (!ts_node_is_null(content)) {
                language = code_language(std::move(name));
                ranges = content_ranges(content);
            }
        }
        std::size_t size = 0;
        for (const auto& range : ranges) size += range.end_byte - range.start_byte;
        if (language && language->query() && !ranges.empty() &&
            size <= std::min(std::size_t{1} * 1024 * 1024, kMaxBytes - bytes)) {
            ts_parser_reset(parser.get());
            ts_parser_set_language(parser.get(), language->grammar());
            if (ts_parser_set_included_ranges(parser.get(), ranges.data(),
                                              static_cast<std::uint32_t>(ranges.size()))) {
                struct Context {
                    const TextSnapshot* text;
                    const std::function<bool()>* cancelled;
                } context{&text, &cancelled};
                const TSInput input{
                    &context,
                    [](void* payload, std::uint32_t at, TSPoint, std::uint32_t* count) {
                        const auto& source = *static_cast<const Context*>(payload)->text;
                        const auto chunk = source.chunk_at(at);
                        const auto value = chunk.data.empty() ? std::string_view{}
                                                              : chunk.data.substr(at - chunk.start);
                        *count = static_cast<std::uint32_t>(value.size());
                        return value.empty() ? "" : value.data();
                    },
                    TSInputEncodingUTF8,
                    nullptr,
                };
                TSParseOptions options{};
                options.payload = &context;
                options.progress_callback = [](TSParseState* state) {
                    return (*static_cast<const Context*>(state->payload)->cancelled)();
                };
                if (auto* parsed =
                        ts_parser_parse_with_options(parser.get(), nullptr, input, options)) {
                    result.emplace_back(std::move(language), parsed);
                    bytes += size;
                } else if (cancelled()) {
                    ts_tree_cursor_delete(&cursor);
                    return std::nullopt;
                }
            }
        }
        if (kind != "inline" && kind != "pipe_table_cell" && kind != "fenced_code_block" &&
            ts_tree_cursor_goto_first_child(&cursor))
            continue;
        while (!ts_tree_cursor_goto_next_sibling(&cursor))
            if (!ts_tree_cursor_goto_parent(&cursor)) {
                done = true;
                break;
            }
    }
    ts_tree_cursor_delete(&cursor);
    return result;
}
}  // namespace b3ed::syntax
