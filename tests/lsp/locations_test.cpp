// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors

#include "lsp/locations.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <limits>

#include "tests/temp_dir.hpp"

using namespace b3ed;
using namespace b3ed::lsp;

namespace {

json::Value position(std::int64_t line, std::int64_t character) {
    json::Object value;
    value.set("line", line);
    value.set("character", character);
    return value;
}

json::Value range(std::int64_t line, std::int64_t character, std::int64_t end_line,
                  std::int64_t end_character) {
    json::Object value;
    value.set("start", position(line, character));
    value.set("end", position(end_line, end_character));
    return value;
}

json::Value location(const std::filesystem::path& path, json::Value span) {
    json::Object value;
    value.set("uri", uri_from_path(path));
    value.set("range", std::move(span));
    return value;
}

}  // namespace

TEST_CASE("lsp locations: deduplicate normalized paths and keep server order") {
    test::TempDir dir;
    const auto a = dir.path() / "a.cpp";
    const auto b = dir.path() / "b.cpp";
    const auto first = location(b, range(9, 2, 9, 5));
    const json::Array response{first, location(a, range(0, 0, 0, 0)), first,
                               location(dir.path() / "sub" / ".." / "b.cpp", range(9, 2, 9, 5))};
    const auto locations = parse_locations(response);
    REQUIRE(locations.size() == 2);
    CHECK(locations[0] == Location{b, 9, 2, 9, 5});
    CHECK(locations[1] == Location{a, 0, 0, 0, 0});
    CHECK(parse_locations(first) == std::vector<Location>{locations[0]});
    CHECK(parse_locations(json::Value(nullptr)).empty());
}

TEST_CASE("lsp locations: LocationLink selects the symbol rather than the whole declaration") {
    test::TempDir dir;
    const auto file = dir.path() / "symbol.cpp";
    json::Object link;
    link.set("targetUri", uri_from_path(file));
    link.set("targetRange", range(0, 0, 30, 0));
    link.set("targetSelectionRange", range(2, 4, 2, 8));
    const auto locations = parse_locations(json::Array{json::Value(std::move(link))});
    REQUIRE(locations.size() == 1);
    CHECK(locations[0] == Location{file, 2, 4, 2, 8});
}

TEST_CASE("lsp locations: invalid coordinates, reversed ranges and unsupported URIs are ignored") {
    test::TempDir dir;
    const auto file = dir.path() / "x.cpp";
    json::Object remote;
    remote.set("uri", "https://example.com/x.cpp");
    remote.set("range", range(0, 0, 0, 3));
    json::Object invalid_path;
    invalid_path.set("uri", uri_from_path(file) + "%00other");
    invalid_path.set("range", range(0, 0, 0, 3));
    const json::Array response{
        json::Value(std::move(invalid_path)),
        location(file, range(-1, 0, 0, 1)),
        location(file, range(0, -1, 0, 1)),
        location(file, range(1, 0, 0, 3)),
        location(file, range(0, 4, 0, 3)),
        location(file, range(0, 0, 0, std::numeric_limits<std::int64_t>::max())),
        location(file, json::Object{}),
        json::Value(std::move(remote)),
        json::Value(42),
        location(file, range(0, 1, 1, 0)),
    };
    const auto locations = parse_locations(response);
    REQUIRE(locations.size() == 1);
    CHECK(locations[0] == Location{file, 0, 1, 1, 0});
}

TEST_CASE("lsp locations: convert UTF-16 and UTF-8 columns against the document snapshot") {
    const PieceTree text("header\naé😀name\nlast");
    const Location utf16{{}, 1, 4, 1, 8};
    auto span = location_range(text, utf16, Encoding::kUtf16);
    CHECK(text.substr(span.start, span.end - span.start) == "name");
    const Location utf8{{}, 1, 7, 1, 11};
    const auto bytes = location_range(text, utf8, Encoding::kUtf8);
    CHECK(bytes.start == span.start);
    CHECK(bytes.end == span.end);
    const Location multiline{{}, 1, 4, 2, 4};
    span = location_range(text, multiline, Encoding::kUtf16);
    CHECK(text.substr(span.start, span.end - span.start) == "name\nlast");
    const Location beyond{{}, 99, 0, 99, 5};
    span = location_range(text, beyond, Encoding::kUtf16);
    CHECK(span.start == text.size());
    CHECK(span.end == text.size());
}
