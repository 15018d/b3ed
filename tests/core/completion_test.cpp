// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Общие дополнения доступны плагинам без языкового протокола.
#include <doctest/doctest.h>
#include "core/completion.hpp"
using namespace b3ed;
using namespace b3ed::completion;

TEST_CASE("completion: snippets expand to text and a placeholder to select") {
    auto s = expand_snippet("square(${1:int x})");
    CHECK(s.text == "square(int x)");
    REQUIRE(s.placeholder);
    CHECK(s.text.substr(s.placeholder->first, s.placeholder->second - s.placeholder->first) ==
          "int x");

    s = expand_snippet("for (${1:i} = 0; $1 < ${2:n}; ++$1) {\n\t$0\n}");
    CHECK(s.text == "for (i = 0; i < n; ++i) {\n\t\n}");  // повтор позиции сохраняет её значение
    CHECK(s.placeholder == std::pair<std::size_t, std::size_t>{5, 6});

    s = expand_snippet("f(${1:a, ${2:b}})$0");
    CHECK(s.text == "f(a, b)");
    CHECK(s.placeholder == std::pair<std::size_t, std::size_t>{2, 6});

    s = expand_snippet("${1|one,two|} \\$x ${TM_FILENAME:file} $HOME");
    CHECK(s.text == "one $x file HOME");
    CHECK(expand_snippet("foo()$0").placeholder ==
          std::nullopt);  // $0 в конце — просто каретка в конце
    CHECK(expand_snippet("price $ 5").text == "price $ 5");
}

TEST_CASE("completion: malformed snippet nesting and large tab stops are bounded") {
    CHECK(expand_snippet("${999999999999999999999:value}").text == "value");
    std::string nested;
    for (int i = 0; i < 10000; ++i) nested += "${1:";
    nested += "value";
    nested.append(10000, '}');
    CHECK(expand_snippet(nested).text.empty());
}

TEST_CASE("completion: ranking and edit ranges work without language services") {
    CompletionList list;
    CompletionItem item;
    item.label = "square"; item.filter = "square"; item.sort = "1";
    item.edit_start = 0; item.edit_end = 7; item.additional = {{11, 11, "!"}};
    list.items.push_back(item);
    item.label = "sequence"; item.filter = "sequence"; item.sort = "2";
    list.items.push_back(item);
    const auto ranked = rank_completion(list.items, "squ");
    REQUIRE_FALSE(ranked.empty());
    CHECK(ranked.front().index == 0);
    CHECK(rank_completion(list.items, "zz").empty());
    const TextChange changes[] = {{3, 0, 3}, {4, 2, 0}};
    rebase_completion(list, changes);
    CHECK(list.items[0].edit_start == 0);
    CHECK(list.items[0].edit_end == 8);
    CHECK(list.items[0].additional[0].start == 12);
    CHECK(list.items[0].additional[0].end == 12);
}
