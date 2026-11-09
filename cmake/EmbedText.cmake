# SPDX-License-Identifier: GPL-3.0-or-later
# b3ed_embed_text(<target> <file> <symbol>)
#
# Встраивает текстовый файл (конфиги по умолчанию: кеймап, темы, ...) в бинарник как
#   namespace b3ed::embedded { extern const std::string_view <symbol>; }
# Файл остаётся обычным JSON в репозитории: его видно, его можно скопировать,
# а при изменении он автоматически перевстраивается (зависимость CMake).
function(b3ed_embed_text target file symbol)
  if(IS_ABSOLUTE "${file}")
    set(src "${file}")  # файл из зависимости (запросы подсветки грамматик)
  else()
    set(src "${CMAKE_CURRENT_SOURCE_DIR}/${file}")
  endif()
  set(out "${CMAKE_CURRENT_BINARY_DIR}/embedded_${symbol}.cpp")
  file(READ "${src}" content)
  # Разделитель raw-строки не должен встречаться в содержимом.
  string(FIND "${content}" ")b3ed_embed\"" collision)
  if(NOT collision EQUAL -1)
    message(FATAL_ERROR "${file} contains the raw string delimiter )b3ed_embed\"")
  endif()
  file(CONFIGURE OUTPUT "${out}" CONTENT
"// Сгенерировано из ${file} — не редактировать.
#include <string_view>
namespace b3ed::embedded {
extern const std::string_view ${symbol};
const std::string_view ${symbol} = R\"b3ed_embed(@content@)b3ed_embed\";
}  // namespace b3ed::embedded
" @ONLY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
  target_sources(${target} PRIVATE "${out}")
endfunction()
