// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/workspace_edit.hpp"

#include <doctest/doctest.h>

#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::lsp;

namespace {
json::Value span(int start, int end) {
    json::Object a;
    a.set("line", 0);
    a.set("character", start);
    json::Object b;
    b.set("line", 0);
    b.set("character", end);
    json::Object range;
    range.set("start", std::move(a));
    range.set("end", std::move(b));
    return range;
}
json::Value edit(int start, int end, std::string text = "name") {
    json::Object value;
    value.set("range", span(start, end));
    value.set("newText", std::move(text));
    return value;
}
json::Value changes(const std::filesystem::path& path, json::Array edits) {
    json::Object files;
    files.set(uri_from_path(path), std::move(edits));
    json::Object value;
    value.set("changes", std::move(files));
    return value;
}
}  // namespace

TEST_CASE("workspace edit: parse text edits, normalize line endings and prefer documentChanges") {
    test::TempDir dir;
    const auto path = dir.path() / "x.c";
    const auto value = changes(path, {edit(0, 4, "a\r\nb\r")});
    const auto documents = parse_workspace_edit(value);
    REQUIRE(documents);
    REQUIRE(documents->size() == 1);
    CHECK((*documents)[0].path == path);
    CHECK_FALSE((*documents)[0].version);
    CHECK((*documents)[0].edits[0].text == "a\nb\n");
    json::Object versioned;
    versioned.set("uri", uri_from_path(path));
    versioned.set("version", 7);
    json::Object document;
    document.set("textDocument", std::move(versioned));
    document.set("edits", json::Array{edit(0, 4)});
    json::Object response;
    response.set("changes", 42);  // игнорируется, если есть documentChanges
    response.set("documentChanges", json::Array{json::Value(std::move(document))});
    const auto result = parse_workspace_edit(response);
    REQUIRE(result);
    REQUIRE(result->size() == 1);
    CHECK(result->front().version == 7);
    CHECK(parse_workspace_edit(json::Value(nullptr))->empty());
}

TEST_CASE("workspace edit: invalid entries and file operations reject the whole response") {
    test::TempDir dir;
    const auto path = dir.path() / "x.c";
    CHECK_FALSE(parse_workspace_edit(changes(path, {edit(0, 2), edit(4, 3)})));
    json::Object missing;
    missing.set("range", span(0, 2));
    CHECK_FALSE(parse_workspace_edit(changes(path, {edit(0, 2), missing})));
    json::Object operation;
    operation.set("kind", "create");
    operation.set("uri", uri_from_path(path));
    json::Object response;
    response.set("documentChanges", json::Array{operation});
    CHECK_FALSE(parse_workspace_edit(response));
    json::Object annotated;
    annotated.set("range", span(0, 2));
    annotated.set("newText", "x");
    annotated.set("annotationId", "confirm");
    CHECK_FALSE(parse_workspace_edit(changes(path, {annotated})));
}

TEST_CASE("workspace edit: strict UTF-16 ranges, ordering, overlap and UTF-8 boundaries") {
    test::TempDir dir;
    const auto path = dir.path() / "x.c";
    const PieceTree text("é😀 name");
    auto documents = parse_workspace_edit(changes(path, {edit(4, 8), edit(0, 1, "e")}));
    REQUIRE(documents);
    auto plan = plan_text_edits(documents->front().edits, text, lsp::Encoding::kUtf16);
    REQUIRE(plan);
    REQUIRE(plan->size() == 2);
    CHECK((*plan)[0].range == TextRange{0, 2});
    CHECK((*plan)[1].range == TextRange{7, 11});
    for (const auto& bounds : {std::pair{2, 3}, std::pair{4, 99}}) {
        documents = parse_workspace_edit(changes(path, {edit(bounds.first, bounds.second)}));
        REQUIRE(documents);
        CHECK_FALSE(plan_text_edits(documents->front().edits, text, lsp::Encoding::kUtf16));
    }
    documents = parse_workspace_edit(changes(path, {edit(1, 2)}));
    REQUIRE(documents);
    CHECK_FALSE(plan_text_edits(documents->front().edits, text, lsp::Encoding::kUtf8));
    documents = parse_workspace_edit(changes(path, {edit(0, 3), edit(1, 3)}));
    REQUIRE(documents);
    CHECK_FALSE(plan_text_edits(documents->front().edits, text, lsp::Encoding::kUtf16));
}

TEST_CASE("workspace edit: prepareRename validates its range and supports fallback") {
    const PieceTree text("int café;");
    auto name = prepare_rename_name(span(4, 8), text, 4, lsp::Encoding::kUtf16, "fallback");
    REQUIRE(name);
    CHECK(*name == "café");
    CHECK_FALSE(
        prepare_rename_name(json::Value(nullptr), text, 4, lsp::Encoding::kUtf16, "fallback"));
    CHECK_FALSE(prepare_rename_name(span(4, 99), text, 4, lsp::Encoding::kUtf16, "fallback"));
    CHECK_FALSE(prepare_rename_name(span(4, 8), text, 0, lsp::Encoding::kUtf16, "fallback"));
    json::Object result;
    result.set("range", span(4, 8));
    result.set("placeholder", "symbol");
    CHECK(*prepare_rename_name(result, text, 4, lsp::Encoding::kUtf16, "fallback") == "symbol");
    json::Object fallback;
    fallback.set("defaultBehavior", true);
    CHECK(*prepare_rename_name(fallback, text, 4, lsp::Encoding::kUtf16, "fallback") == "fallback");
}

TEST_CASE("workspace edit: document versions and duplicate documents are validated") {
    test::TempDir dir;
    const auto path = dir.path() / "x.c";
    const auto response = [&](json::Value version, bool duplicate) {
        json::Object document;
        document.set("uri", uri_from_path(path));
        document.set("version", std::move(version));
        json::Object value;
        value.set("textDocument", std::move(document));
        value.set("edits", json::Array{edit(0, 3)});
        json::Array entries{value};
        if (duplicate) entries.emplace_back(value);
        json::Object workspace;
        workspace.set("documentChanges", std::move(entries));
        return parse_workspace_edit(workspace);
    };
    REQUIRE(response(json::Value(nullptr), false));
    CHECK_FALSE(response(json::Value("wrong"), false));
    CHECK_FALSE(response(json::Value(1), true));
    CHECK_FALSE(response(json::Value(-1), false));
}
