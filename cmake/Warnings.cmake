# SPDX-License-Identifier: GPL-3.0-or-later
# b3ed_set_warnings(<target>) — единые предупреждения для всех наших целей.
function(b3ed_set_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    if(B3ED_WERROR)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(${target} PRIVATE
      -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
      -Wnon-virtual-dtor -Wold-style-cast -Wnull-dereference)
    if(B3ED_WERROR)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
    b3ed_apply_sanitizers(${target})
  endif()
endfunction()

# Санитайзеры без наших предупреждений — и для чужого кода, который работает в наших
# потоках (рантайм tree-sitter: деревья передаются между потоками, TSan должен видеть
# его атомарные счётчики ссылок).
function(b3ed_apply_sanitizers target)
  if(MSVC)
    return()
  endif()
  if(B3ED_SANITIZE)
    target_compile_options(${target} PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(${target} PUBLIC -fsanitize=address,undefined)
  endif()
  if(B3ED_TSAN)
    target_compile_options(${target} PUBLIC -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(${target} PUBLIC -fsanitize=thread)
  endif()
endfunction()
