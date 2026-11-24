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

# Двоичный ресурс: массив байтов сохраняет NUL и не упирается в ограничения
# длины строковых литералов компилятора. Генератор и файлы рядом с b3ed не нужны.
function(b3ed_embed_binary target file symbol expected_sha256)
  set(src "${PROJECT_SOURCE_DIR}/${file}")
  file(SHA256 "${src}" actual_sha256)
  if(NOT actual_sha256 STREQUAL expected_sha256)
    message(FATAL_ERROR "${file}: resource SHA-256 mismatch")
  endif()
  file(READ "${src}" hex HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," escaped "${hex}")
  string(LENGTH "${escaped}" length)
  set(literals "")
  set(offset 0)
  while(offset LESS length)
    math(EXPR remaining "${length} - ${offset}")
    if(remaining GREATER 5120)
      set(remaining 5120)
    endif()
    string(SUBSTRING "${escaped}" ${offset} ${remaining} chunk)
    string(APPEND literals "${chunk}\n")
    math(EXPR offset "${offset} + ${remaining}")
  endwhile()
  set(out "${CMAKE_CURRENT_BINARY_DIR}/embedded_${symbol}.cpp")
  file(CONFIGURE OUTPUT "${out}" CONTENT
"// Сгенерировано из ${file} — не редактировать.
#include <string_view>
namespace b3ed::embedded {
namespace { constexpr unsigned char data[] = {
@literals@};
}
std::string_view ${symbol}() noexcept {
  return {reinterpret_cast<const char*>(data), sizeof(data)};
}
}
" @ONLY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
  target_sources(${target} PRIVATE "${out}")
endfunction()
