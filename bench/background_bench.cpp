// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Фазы сценариев с таймаутами: поиск, оформление результатов и фоновый разбор.
// b3ed_background_bench [число C-функций, по умолчанию 20000]. Без окна и дискового I/O.
#include <tree_sitter/api.h>

#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "core/document.hpp"
#include "core/find.hpp"
#include "syntax/highlighter.hpp"
#include "workspace/project_search.hpp"

namespace {
using Clock = std::chrono::steady_clock;

template <class Fn>
bool measure(const char* phase, const Fn& fn) {
    const auto wall = Clock::now();
#ifdef __linux__
    const auto cpu = std::clock();
#endif
    const bool ok = fn();
    const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - wall).count();
    std::cout << std::left << std::setw(24) << phase << std::right << std::fixed
              << std::setprecision(3) << " wall_ms=" << std::setw(10) << elapsed;
#ifdef __linux__
    const auto cpu_ms = 1000.0 * static_cast<double>(std::clock() - cpu) / CLOCKS_PER_SEC;
    std::cout << " cpu_ms=" << std::setw(10) << cpu_ms;
#endif
    std::cout << " status=" << (ok ? "ok" : "failed") << '\n';
    std::cout.flush();
    return ok;
}

struct Input {
    b3ed::TextSnapshot text;
    std::size_t reads = 0;
    std::size_t bytes = 0;
};

const char* read_snapshot(void* payload, std::uint32_t byte, TSPoint /*point*/,
                          std::uint32_t* bytes_read) {
    auto& input = *static_cast<Input*>(payload);
    ++input.reads;
    const auto chunk = input.text.chunk_at(byte);
    if (chunk.data.empty()) {
        *bytes_read = 0;
        return "";
    }
    const auto rest = chunk.data.substr(byte - chunk.start);
    *bytes_read = static_cast<std::uint32_t>(rest.size());
    input.bytes += rest.size();
    return rest.data();
}
}  // namespace

int main(int argc, char* const argv[]) {
    using namespace b3ed;
    std::size_t functions = 20000;
    if (argc > 2) return 2;
    if (argc == 2) {
        const std::string_view argument(argv[1]);
        const auto [end, error] =
            std::from_chars(argument.data(), argument.data() + argument.size(), functions);
        if (error != std::errc{} || end != argument.data() + argument.size() || functions == 0 ||
            functions > 100000)
            return 2;
    }

    constexpr std::size_t kHits = ProjectSearch::kMaxHits;
    std::optional<Document> search_document;
    if (!measure("search document", [&] {
            search_document.emplace(std::string(kHits + 1, 'a'), LineEnding::LF);
            return true;
        }))
        return 1;
    if (!search_document) return 1;
    const auto finder = Finder::create({.pattern = "a", .case_sensitive = true});
    if (!finder) return 1;
    std::vector<TextRange> matches;
    if (!measure("search matches", [&] {
            auto found = finder->find_all(search_document->text(),
                                          {0, search_document->text().size()}, kHits);
            if (!found) return false;
            matches = std::move(*found);
            return matches.size() == kHits;
        }))
        return 1;
    if (!measure("search line positions", [&] {
            for (const auto& match : matches)
                if (search_document->text().line_of_offset(match.start) != 0 ||
                    search_document->text().line_of_offset(match.end) != 0)
                    return false;
            return true;
        }))
        return 1;
    if (!measure("search line previews", [&] {
            const auto hits = line_hits(search_document->text(), matches);
            return hits.size() == kHits && hits.back().column == kHits - 1;
        }))
        return 1;

    std::string source;
    if (!measure("syntax source", [&] {
            for (std::size_t i = 0; i < functions; ++i)
                source += "int f" + std::to_string(i) + "(int a) { return a * 2; }\n";
            return true;
        }))
        return 1;
    std::shared_ptr<Document> document;
    if (!measure("syntax document", [&] {
            document = std::make_shared<Document>(source, LineEnding::LF);
            return true;
        }))
        return 1;
    const auto language = syntax::Languages::builtin().get("c");
    if (!language) return 1;
    std::atomic<std::size_t> notifications{0};
    auto service = std::make_unique<syntax::SyntaxService>([&] { ++notifications; });
    {
        const syntax::Highlighter closed(*service, language, document);
    }
    auto highlighter = std::make_unique<syntax::Highlighter>(*service, language, document);
    if (!measure("syntax rapid edits", [&] {
            for (int i = 0; i < 50; ++i)
                if (!document->insert(0, "x")) return false;
            return static_cast<bool>(document->erase(0, 50));
        }))
        return 1;
    // Диагностика дожидается полного результата; лимит проверяемого теста остаётся 5 с.
    if (!measure("syntax wait ready",
                 [&] { return highlighter->wait_ready(std::chrono::seconds(30)); }))
        return 1;
    if (!measure("syntax destroy", [&] {
            highlighter.reset();
            service.reset();
            return true;
        }))
        return 1;
    std::cout << "syntax bytes=" << source.size() << " pieces=" << document->text().piece_count()
              << " notifications=" << notifications.load() << '\n';

    using Parser = std::unique_ptr<TSParser, decltype(&ts_parser_delete)>;
    using Tree = std::unique_ptr<TSTree, decltype(&ts_tree_delete)>;
    const Parser parser(ts_parser_new(), ts_parser_delete);
    if (!parser || !ts_parser_set_language(parser.get(), language->grammar())) return 1;
    Tree tree(nullptr, ts_tree_delete);
    Input input{document->snapshot()};
    if (!measure("parser snapshot", [&] {
            tree.reset(ts_parser_parse(parser.get(), nullptr,
                                       {&input, read_snapshot, TSInputEncodingUTF8, nullptr}));
            return tree && !ts_node_has_error(ts_tree_root_node(tree.get()));
        }))
        return 1;
    std::cout << "parser reads=" << input.reads << " bytes_supplied=" << input.bytes << '\n';
    tree.reset();
    ts_parser_reset(parser.get());
    if (!measure("parser flat string", [&] {
            tree.reset(ts_parser_parse_string(parser.get(), nullptr, source.data(),
                                              static_cast<std::uint32_t>(source.size())));
            return tree && !ts_node_has_error(ts_tree_root_node(tree.get()));
        }))
        return 1;
}
