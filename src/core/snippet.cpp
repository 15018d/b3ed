// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "core/snippet.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <set>

#include "core/line_endings.hpp"
#include "core/utf8.hpp"

namespace b3ed {
namespace {
struct Node {
    enum class Kind { Text, Stop, Variable } kind = Kind::Text;
    std::string text;
    std::uint32_t index = 0;
    std::vector<Node> children;
    std::shared_ptr<const std::vector<std::string>> choices;
    std::shared_ptr<const SnippetTransform> transform;
    bool default_value = false;
};
bool name_byte(char c, bool first = false) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           (!first && c >= '0' && c <= '9');
}
class Parser {
public:
    explicit Parser(std::string_view source) : source_(source) {}
    std::vector<Node> parse(char stop = 0, unsigned depth = 0) {
        std::vector<Node> out;
        if (depth >= 64) {
            fail("Snippet nesting exceeds 64 levels");
            return out;
        }
        while (pos_ < source_.size() && source_[pos_] != stop && error) {
            if (++nodes_ > 4096) {
                fail("Too many snippet nodes");
                break;
            }
            Node node;
            if (source_[pos_] == '$') {
                ++pos_;
                node = dollar(depth);
            } else {
                while (pos_ < source_.size() && source_[pos_] != stop && source_[pos_] != '$') {
                    char c = source_[pos_++];
                    if (c == '\\' && pos_ < source_.size() &&
                        std::string_view("$}\\").find(source_[pos_]) != std::string_view::npos)
                        c = source_[pos_++];
                    node.text += c;
                }
            }
            out.push_back(std::move(node));
        }
        return out;
    }
    Status error;

private:
    void fail(std::string message) {
        error = Error{static_cast<int>(pos_), std::move(message)};
        pos_ = source_.size();
    }
    bool take(char c) {
        if (pos_ < source_.size() && source_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }
    std::uint32_t number() {
        std::uint32_t n = 0;
        while (pos_ < source_.size() && source_[pos_] >= '0' && source_[pos_] <= '9') {
            const auto digit = static_cast<unsigned>(source_[pos_++] - '0');
            n = n > (static_cast<unsigned>(std::numeric_limits<int>::max()) - digit) / 10
                    ? static_cast<unsigned>(std::numeric_limits<int>::max())
                    : (n * 10) + digit;
        }
        return n;
    }
    std::string slash_part(bool format) {
        std::string out;
        unsigned braces = 0;
        while (pos_ < source_.size()) {
            const auto c = source_[pos_++];
            if (c == '\\' && pos_ < source_.size()) {
                if (source_[pos_] != '/') out += c;
                out += source_[pos_++];
                continue;
            }
            if (format && c == '{') ++braces;
            if (format && c == '}' && braces > 0) --braces;
            if (c == '/' && braces == 0) return out;
            out += c;
        }
        fail("Unclosed snippet transform");
        return {};
    }
    Node dollar(unsigned depth) {
        Node node;
        const bool braced = take('{');
        if (pos_ < source_.size() && source_[pos_] >= '0' && source_[pos_] <= '9') {
            node.kind = Node::Kind::Stop;
            node.index = number();
        } else if (pos_ < source_.size() && name_byte(source_[pos_], true)) {
            node.kind = Node::Kind::Variable;
            while (pos_ < source_.size() && name_byte(source_[pos_])) node.text += source_[pos_++];
        } else {
            if (braced)
                fail("Invalid snippet reference");
            else
                node.text = "$";
            return node;
        }
        if (!braced) return node;
        if (take(':')) {
            node.default_value = true;
            node.children = parse('}', depth + 1);
        } else if (node.kind == Node::Kind::Stop && take('|')) {
            std::vector<std::string> choices(1);
            while (pos_ < source_.size() && source_[pos_] != '|') {
                auto c = source_[pos_++];
                if (c == ',') {
                    if (choices.size() == 128) {
                        fail("Too many snippet choices");
                        break;
                    }
                    choices.emplace_back();
                    continue;
                }
                if (c == '\\' && pos_ < source_.size() &&
                    std::string_view(",|\\").find(source_[pos_]) != std::string_view::npos)
                    c = source_[pos_++];
                choices.back() += c;
            }
            if (!take('|')) fail("Unclosed snippet choice");
            node.choices = std::make_shared<const std::vector<std::string>>(std::move(choices));
        } else if (take('/')) {
            if (++transforms_ > 64) {
                fail("Too many snippet transforms");
                return node;
            }
            const auto pattern = slash_part(false);
            auto format = slash_part(true);
            std::string options;
            while (pos_ < source_.size() && source_[pos_] != '}') options += source_[pos_++];
            const auto transform = compile_snippet_transform(pattern, std::move(format), options);
            if (!transform)
                fail(transform.error().message);
            else
                node.transform = *transform;
        }
        if (!take('}')) fail("Unclosed snippet placeholder");
        return node;
    }
    std::string_view source_;
    std::size_t pos_ = 0;
    std::size_t nodes_ = 0;
    unsigned transforms_ = 0;
};

bool known_variable(std::string_view name) {
    constexpr std::array names{
        "TM_SELECTED_TEXT", "TM_CURRENT_LINE",   "TM_CURRENT_WORD",  "TM_LINE_INDEX",
        "TM_LINE_NUMBER",   "TM_FILENAME",       "TM_FILENAME_BASE", "TM_DIRECTORY",
        "TM_FILEPATH",      "RELATIVE_FILEPATH", "WORKSPACE_NAME",   "WORKSPACE_FOLDER",
        "CLIPBOARD",        "CURSOR_INDEX",      "CURSOR_NUMBER",    "LINE_COMMENT",
    };
    return std::ranges::find(names, name) != names.end();
}
class Renderer {
public:
    Renderer(const SnippetVariables& variables, const SnippetFormat& format)
        : variables_(&variables), format_(&format) {}
    // Определения собираются до раскрытия: повтор может стоять раньше значения.
    void definitions(const std::vector<Node>& nodes) {
        for (const auto& node : nodes) {
            if (node.kind == Node::Kind::Stop) {
                next_variable_ = std::max(next_variable_, node.index + 1);
                if (!node.transform) {
                    const auto at = definitions_.find(node.index);
                    if (at == definitions_.end() ||
                        (!(at->second->default_value || at->second->choices) &&
                         (node.default_value || node.choices)))
                        definitions_[node.index] = &node;
                }
            }
            definitions(node.children);
        }
    }
    void render(const std::vector<Node>& nodes, std::string& out, std::vector<SnippetField>* fields,
                std::vector<std::size_t>& parents, unsigned depth = 0) {
        if (depth >= 64) {
            error = Error{0, "Cyclic or deeply nested snippet"};
            return;
        }
        for (const auto& node : nodes) {
            if (!error) return;
            if (node.kind == Node::Kind::Text) {
                literal(node.text, out);
            } else if (node.kind == Node::Kind::Stop) {
                stop(node, out, fields, parents, depth);
            } else {
                const auto found = variables_->find(node.text);
                const bool known = found != variables_->end() || known_variable(node.text);
                std::string value = found == variables_->end() ? std::string{} : found->second;
                if (value.size() > kMaxSnippetBytes || !utf8::is_valid(value)) {
                    error = Error{0, "Snippet variable must be bounded UTF-8"};
                    return;
                }
                normalize_to_lf(value);
                if (node.transform) {
                    const auto changed = transform_snippet_value(*node.transform, value);
                    if (!changed) {
                        error = changed.error();
                        return;
                    }
                    out += *changed;
                } else if (!value.empty()) {
                    out += value;
                } else if (node.default_value) {
                    render(node.children, out, fields, parents, depth + 1);
                } else if (!known) {
                    auto [at, inserted] = unknown_.try_emplace(node.text, next_variable_);
                    if (inserted) ++next_variable_;
                    const auto begin = out.size();
                    out += node.text;
                    if (fields)
                        fields->push_back(
                            {at->second, {begin, out.size()}, parents, {}, {}, fields->size()});
                }
            }
            if (out.size() > kMaxSnippetBytes || (fields && fields->size() > kMaxSnippetFields)) {
                error = Error{0, "Expanded snippet exceeds its limits"};
                return;
            }
        }
    }
    Status error;

private:
    void literal(std::string_view value, std::string& out) {
        for (const char c : value) {
            if (c == '\t')
                out += format_->indent.unit();
            else if (c == '\n')
                out += "\n" + format_->line_indent;
            else
                out += c;
            if (out.size() > kMaxSnippetBytes) {
                error = Error{0, "Expanded snippet is too large"};
                return;
            }
        }
    }
    std::string value(std::uint32_t index, unsigned depth) {
        if (const auto found = values_.find(index); found != values_.end()) return found->second;
        if (!evaluating_.insert(index).second) {
            error = Error{0, "Cyclic snippet placeholder"};
            return {};
        }
        std::string out;
        if (const auto found = definitions_.find(index); found != definitions_.end()) {
            if (found->second->choices) {
                out = found->second->choices->front();
            } else {
                std::vector<std::size_t> parents;
                render(found->second->children, out, nullptr, parents, depth + 1);
            }
        }
        evaluating_.erase(index);
        values_[index] = out;
        return out;
    }
    void stop(const Node& node, std::string& out, std::vector<SnippetField>* fields,
              std::vector<std::size_t>& parents, unsigned depth) {
        const auto begin = out.size();
        const auto text = value(node.index, depth);
        if (!error) return;
        if (node.transform) {
            const auto transformed = transform_snippet_value(*node.transform, text);
            if (!transformed) {
                error = transformed.error();
                return;
            }
            out += *transformed;
            if (fields)
                fields->push_back(
                    {node.index, {begin, out.size()}, parents, {}, node.transform, fields->size()});
            return;
        }
        const auto definition = definitions_.find(node.index);
        if (definition == definitions_.end()) return;
        std::size_t ordinal = 0;
        if (fields) {
            ordinal = fields->size();
            fields->push_back(
                {node.index, {begin, begin}, parents, definition->second->choices, {}, ordinal});
            parents.push_back(ordinal);
        }
        if (definition->second->choices)
            out += text;
        else
            render(definition->second->children, out, fields, parents, depth + 1);
        if (fields) {
            parents.pop_back();
            (*fields)[ordinal].range.end = out.size();
        }
    }
    const SnippetVariables* variables_;
    const SnippetFormat* format_;
    std::map<std::uint32_t, const Node*> definitions_;
    std::map<std::uint32_t, std::string> values_;
    std::set<std::uint32_t> evaluating_;
    std::map<std::string, std::uint32_t, std::less<>> unknown_;
    std::uint32_t next_variable_ = 1;
};
}  // namespace

Result<ExpandedSnippet> expand_snippet_text(std::string_view source,
                                            const SnippetVariables& variables,
                                            const SnippetFormat& format) {
    if (source.size() > 65536 || !utf8::is_valid(source))
        return Error{0, "Snippet must be UTF-8 and at most 64 KiB"};
    if (format.line_indent.size() > 4096 || format.indent.width < 1 || format.indent.width > 16)
        return Error{0, "Invalid snippet indentation"};
    std::string normalized(source);
    normalize_to_lf(normalized);
    Parser parser(normalized);
    const auto nodes = parser.parse();
    if (!parser.error) return parser.error.error();
    Renderer renderer(variables, format);
    renderer.definitions(nodes);
    ExpandedSnippet out;
    std::vector<std::size_t> parents;
    renderer.render(nodes, out.text, &out.fields, parents);
    if (!renderer.error) return renderer.error.error();
    return out;
}
}  // namespace b3ed
