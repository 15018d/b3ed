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
    if(B3ED_SANITIZE)
      target_compile_options(${target} PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
      target_link_options(${target} PUBLIC -fsanitize=address,undefined)
    endif()
  endif()
endfunction()
