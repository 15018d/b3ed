# SPDX-License-Identifier: GPL-3.0-or-later
# Подавления LeakSanitizer для системных библиотек — подключаются к каждому
# исполняемому файлу в сборке с санитайзерами (см. b3ed_link_sanitizer_support).
if(B3ED_SANITIZE AND NOT MSVC)
  add_library(b3ed_lsan_suppressions OBJECT lsan_suppressions.cpp)
endif()

function(b3ed_link_sanitizer_support target)
  if(TARGET b3ed_lsan_suppressions)
    target_sources(${target} PRIVATE $<TARGET_OBJECTS:b3ed_lsan_suppressions>)
  endif()
endfunction()
