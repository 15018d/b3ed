// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "tests/temp_dir.hpp"
#include "workspace/document_file.hpp"

using namespace b3ed;
using namespace std::string_literals;

namespace {

void put(const std::filesystem::path& p, const std::string& bytes) {
    std::ofstream(p, std::ios::binary) << bytes;
}

std::string slurp(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.is_open());
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

}  // namespace

TEST_CASE("document_file: load, edit, save keeps the file format") {
    test::TempDir dir;
    const auto path = dir.path() / "win.txt";
    put(path, "\xEF\xBB\xBF" "first\r\nsecond\r\n");

    auto loaded = load_document(path);
    REQUIRE(loaded);
    Document& doc = loaded->document;
    CHECK(doc.text().text() == "first\nsecond\n");
    CHECK(doc.line_ending() == LineEnding::CRLF);
    CHECK(doc.has_bom());

    REQUIRE(doc.insert(doc.text().line_start(1), "inserted\n"));
    CHECK(doc.is_modified());
    REQUIRE(save_document(doc, path));
    CHECK_FALSE(doc.is_modified());
    CHECK(slurp(path) == "\xEF\xBB\xBF" "first\r\ninserted\r\nsecond\r\n");
}

TEST_CASE("document_file: large file roundtrip") {
    test::TempDir dir;
    const auto path = dir.path() / "big.txt";
    std::string content;
    for (int i = 0; i < 100000; ++i) content += "line " + std::to_string(i) + "\n";
    put(path, content);

    auto loaded = load_document(path);
    REQUIRE(loaded);
    CHECK(loaded->document.text().line_count() == 100001);
    loaded->document.set_encoding(Encoding::Utf16LE, true);
    REQUIRE(save_document(loaded->document, path));

    auto again = load_document(path);
    REQUIRE(again);
    CHECK(again->document.encoding() == Encoding::Utf16LE);
    CHECK(again->document.text().text() == content);
}

TEST_CASE("document_file: failed save keeps both file and modified state") {
    test::TempDir dir;
    const auto path = dir.path() / "keep.txt";
    put(path, "original");

    Document doc = Document::from_bytes("bad \xFF byte");
    doc.set_encoding(Encoding::Utf16LE, true);  // невалидный UTF-8 не выразить в UTF-16
    REQUIRE(doc.insert(0, "!"));

    const Status st = save_document(doc, path);
    REQUIRE_FALSE(st);
    CHECK(st.error().message.find("keep.txt") != std::string::npos);
    CHECK(slurp(path) == "original");
    CHECK(doc.is_modified());
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()), {}) == 1);

    REQUIRE(save_document(doc, path, {.allow_lossy = true}));
    CHECK_FALSE(doc.is_modified());
}

TEST_CASE("document_file: missing file") {
    test::TempDir dir;
    auto r = load_document(dir.path() / "nope.txt");
    REQUIRE_FALSE(r);
    CHECK(r.error().message.find("nope.txt") != std::string::npos);
}
