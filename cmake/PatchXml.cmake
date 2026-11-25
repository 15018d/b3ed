# SPDX-License-Identifier: GPL-3.0-or-later
# XML 0.7.0: Unicode-имена по XML 1.0 §2.3, без глобальной локали процесса.
# Сканер upstream использует iswalpha/iswalnum и сужает кодовую точку до char,
# поэтому в C locale не принимает кириллицу, а разные Unicode-имена могут совпасть.
# Архив остаётся исходным; компилируется отдельная копия сканера.
set(patched "${CMAKE_CURRENT_BINARY_DIR}/xml-patched")
file(READ "${B3ED_GRAMMAR_xml_DIR}/../common/scanner.h" common)
set(old [=[/// Check if the character is valid in a name
/// TODO: explicitly follow https://www.w3.org/TR/xml11/#NT-Name
static inline bool is_valid_name_char(wchar_t chr) {
    return iswalnum(chr) || chr == '_' || chr == ':' || chr == '.' || chr == '-' || chr == 0xB7;
}

/// Check if the character is valid to start a name
/// TODO: explicitly follow https://www.w3.org/TR/xml11/#NT-NameStartChar
static inline bool is_valid_name_start_char(wchar_t chr) {
    return iswalpha(chr) || chr == '_' || chr == ':';
}]=])
set(new [=[// XML 1.0 Fifth Edition: https://www.w3.org/TR/REC-xml/#NT-NameStartChar
static inline bool is_valid_name_start_char(int32_t c) {
    return c == ':' || c == '_' || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) ||
           (c >= 0xF8 && c <= 0x2FF) || (c >= 0x370 && c <= 0x37D) ||
           (c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) ||
           (c >= 0x2070 && c <= 0x218F) || (c >= 0x2C00 && c <= 0x2FEF) ||
           (c >= 0x3001 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFDCF) ||
           (c >= 0xFDF0 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0xEFFFF);
}
static inline bool is_valid_name_char(int32_t c) {
    return is_valid_name_start_char(c) || c == '-' || c == '.' ||
           (c >= '0' && c <= '9') || c == 0xB7 || (c >= 0x300 && c <= 0x36F) ||
           (c >= 0x203F && c <= 0x2040);
}]=])
string(FIND "${common}" "${old}" found)
if(found EQUAL -1)
  message(FATAL_ERROR "tree-sitter-xml changed: review Unicode name classification patch")
endif()
string(REPLACE "${old}" "${new}" common "${common}")
file(CONFIGURE OUTPUT "${patched}/common/scanner.h" CONTENT "${common}" @ONLY)
file(READ "${B3ED_GRAMMAR_xml_DIR}/src/scanner.c" scanner)
set(old "        array_push(&tag_name, (char)lexer->lookahead);")
string(REGEX MATCHALL "array_push\\(&tag_name, \\(char\\)lexer->lookahead\\)" occurrences "${scanner}")
list(LENGTH occurrences count)
if(NOT count EQUAL 2)
  message(FATAL_ERROR "tree-sitter-xml changed: review Unicode tag encoding patch")
endif()
set(new [=[        // Храним UTF-8, чтобы сравнение и сериализация различали полные имена.
        const uint32_t c = (uint32_t)lexer->lookahead;
        if (c >= 0x10000) array_push(&tag_name, (char)(0xF0 | (c >> 18)));
        else if (c >= 0x800) array_push(&tag_name, (char)(0xE0 | (c >> 12)));
        else if (c >= 0x80) array_push(&tag_name, (char)(0xC0 | (c >> 6)));
        if (c >= 0x10000) array_push(&tag_name, (char)(0x80 | ((c >> 12) & 0x3F)));
        if (c >= 0x800) array_push(&tag_name, (char)(0x80 | ((c >> 6) & 0x3F)));
        array_push(&tag_name, (char)(c < 0x80 ? c : (0x80 | (c & 0x3F))));]=])
string(REPLACE "${old}" "${new}" scanner "${scanner}")
file(CONFIGURE OUTPUT "${patched}/xml/src/scanner.c" CONTENT "${scanner}" @ONLY)
set_property(TARGET tree_sitter_xml PROPERTY SOURCES
  "${B3ED_GRAMMAR_xml_DIR}/src/parser.c" "${patched}/xml/src/scanner.c")
