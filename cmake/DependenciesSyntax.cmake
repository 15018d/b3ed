# SPDX-License-Identifier: GPL-3.0-or-later
# Подсветка синтаксиса: рантайм tree-sitter и грамматики (все — MIT).
#
# Архивы тегов GitHub закреплены по SHA-256 (GitHub гарантирует стабильность архивов
# тегов). Собственные CMakeLists.txt зависимостей не выполняются (SOURCE_SUBDIR указывает
# на несуществующий каталог): собираем ровно нужные файлы — рантайм одним TU (lib.c),
# грамматики — parser.c (+ scanner.c). Запросы подсветки (queries/*.scm) встраиваются
# в бинарник в b3ed_syntax.
#
# Новая грамматика: b3ed_grammar(<id> <repo> <tag> <sha256> [SCANNER] [SUBDIR <путь>])
# и запись в src/syntax/language.cpp.
include(FetchContent)

FetchContent_Declare(tree_sitter
  URL      https://github.com/tree-sitter/tree-sitter/archive/refs/tags/v0.25.10.tar.gz
  URL_HASH SHA256=ad5040537537012b16ef6e1210a572b927c7cdc2b99d1ee88d44a7dcdc3ff44c
  DOWNLOAD_DIR "${B3ED_DOWNLOAD_DIR}" DOWNLOAD_NAME tree-sitter-v0.25.10.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SOURCE_SUBDIR _no_cmake)
FetchContent_MakeAvailable(tree_sitter)
include(${CMAKE_CURRENT_LIST_DIR}/PatchTreeSitter.cmake)

add_library(tree_sitter STATIC ${B3ED_TREE_SITTER_SOURCE})
target_include_directories(tree_sitter SYSTEM PUBLIC ${tree_sitter_SOURCE_DIR}/lib/include
                                           PRIVATE ${tree_sitter_SOURCE_DIR}/lib/src
                                                   ${tree_sitter_SOURCE_DIR}/lib/src/wasm)
set_target_properties(tree_sitter PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(tree_sitter PRIVATE _POSIX_C_SOURCE=200112L _DEFAULT_SOURCE)
target_compile_options(tree_sitter PRIVATE $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
b3ed_apply_sanitizers(tree_sitter)

# Несколько грамматик одного архива (TypeScript/TSX) используют общие исходники.
function(b3ed_grammar_library id dir scanner)
  set(sources "${dir}/src/parser.c")
  if(scanner)
    list(APPEND sources "${dir}/src/scanner.c")
  endif()
  add_library(tree_sitter_${id} STATIC ${sources})
  target_include_directories(tree_sitter_${id} SYSTEM PRIVATE "${dir}/src")
  set_target_properties(tree_sitter_${id} PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON)
  target_compile_options(tree_sitter_${id} PRIVATE $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>)
endfunction()

# b3ed_grammar(<id> <repo> <tag> <sha256> [SCANNER] [SUBDIR <путь>])
# Создаёт цель tree_sitter_<id> и переменную B3ED_GRAMMAR_<id>_DIR (корень исходников).
function(b3ed_grammar id repo tag sha)
  cmake_parse_arguments(G "SCANNER" "SUBDIR" "" ${ARGN})
  FetchContent_Declare(grammar_${id}
    URL      https://github.com/${repo}/archive/refs/tags/${tag}.tar.gz
    URL_HASH SHA256=${sha}
    DOWNLOAD_DIR "${B3ED_DOWNLOAD_DIR}" DOWNLOAD_NAME grammar-${id}-${tag}.tar.gz  # теги у грамматик совпадают
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _no_cmake)
  FetchContent_MakeAvailable(grammar_${id})
  set(dir ${grammar_${id}_SOURCE_DIR})
  b3ed_grammar_library(${id} "${dir}/${G_SUBDIR}" ${G_SCANNER})
  set(B3ED_GRAMMAR_${id}_DIR ${dir} PARENT_SCOPE)
endfunction()

b3ed_grammar(c          tree-sitter/tree-sitter-c          v0.24.1 25dd4bb3dec770769a407e0fc803f424ce02c494a56ce95fedc525316dcf9b48)
b3ed_grammar(cpp        tree-sitter/tree-sitter-cpp        v0.23.4 7a2c55afe3028f4105f25762ea58cc16537d1f5a1dcd9cca90410b3cd5d46051 SCANNER)
b3ed_grammar(python     tree-sitter/tree-sitter-python     v0.23.6 630a0f45eccd9b69a66a07bf47d1568e96a9c855a2f30e0921c8af7121e8af96 SCANNER)
b3ed_grammar(javascript tree-sitter/tree-sitter-javascript v0.23.1 fc5b8f5a491a6db33ca4854b044b89363ff7615f4291977467f52c1b92a0c032 SCANNER)
b3ed_grammar(json       tree-sitter/tree-sitter-json       v0.24.8 acf6e8362457e819ed8b613f2ad9a0e1b621a77556c296f3abea58f7880a9213)
b3ed_grammar(rust       tree-sitter/tree-sitter-rust       v0.24.0 79c9eb05af4ebcce8c40760fc65405e0255e2d562702314b813a5dec1273b9a2 SCANNER)
b3ed_grammar(bash       tree-sitter/tree-sitter-bash       v0.23.3 c682b81d0fe953d19f6632db3ba6e4f2db1efe1784f7a28bc5fcf6355d67335b SCANNER)
b3ed_grammar(go         tree-sitter/tree-sitter-go         v0.23.4 967870d7d120e9b760e538aeb8331a72f70ffcca4f1eaf1e1dea5375886d25d2)
b3ed_grammar(typescript tree-sitter/tree-sitter-typescript v0.23.2 2c4ce711ae8d1218a3b2f899189298159d672870b5b34dff5d937bed2f3e8983 SCANNER SUBDIR typescript)
b3ed_grammar_library(tsx "${B3ED_GRAMMAR_typescript_DIR}/tsx" TRUE)
