# SPDX-License-Identifier: GPL-3.0-or-later
# Установка редактора и уведомлений. Ресурсы языков и шрифты уже встроены;
# Lua-плагины поставляются отдельно и устанавливаются пользователем.
# исходники, SDK и библиотеки зависимостей в установленное дерево не попадают.
include_guard(GLOBAL)

install(TARGETS b3ed RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime)
set(B3ED_INSTALL_LICENSEDIR "${CMAKE_INSTALL_DATADIR}/licenses/b3ed")
set(_b3ed_notices "b3ed ${PROJECT_VERSION}\nCopyright (C) 2026 The b3ed Authors\nGPL-3.0-or-later; see LICENSE.\n\nThird-party license and copyright notices:\n")

function(b3ed_install_notice name filename source)
  if(NOT EXISTS "${source}")
    message(FATAL_ERROR "Missing license for ${name}: ${source}. Review the dependency update.")
  endif()
  install(FILES "${source}" DESTINATION "${B3ED_INSTALL_LICENSEDIR}"
    RENAME "${filename}" COMPONENT Runtime)
  set(_b3ed_notices "${_b3ed_notices}\n${name}: ${filename}\n" PARENT_SCOPE)
endfunction()

b3ed_install_notice("b3ed" LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
b3ed_install_notice("PCRE2, including SLJIT" PCRE2.txt "${pcre2_SOURCE_DIR}/LICENCE.md")
if(B3ED_WITH_TOOLS)
b3ed_install_notice("tree-sitter" tree-sitter.txt "${tree_sitter_SOURCE_DIR}/LICENSE")
b3ed_install_notice("tree-sitter Unicode data" tree-sitter-unicode.txt "${tree_sitter_SOURCE_DIR}/lib/src/unicode/LICENSE")
b3ed_install_notice("libvterm" libvterm.txt "${vterm_SOURCE_DIR}/LICENSE")
endif()
b3ed_install_notice("Lua" Lua.txt "${PROJECT_SOURCE_DIR}/docs/LUA-LICENSE.txt")
b3ed_install_notice("libcurl" curl.txt "${curl_SOURCE_DIR}/COPYING")
b3ed_install_notice("Unicode UCD" Unicode.txt "${PROJECT_SOURCE_DIR}/docs/UNICODE-LICENSE.txt")
if(B3ED_WITH_TOOLS)
foreach(id c cpp python json bash go make java)
  b3ed_install_notice("tree-sitter-${id}" "tree-sitter-${id}.txt" "${B3ED_GRAMMAR_${id}_DIR}/LICENSE")
endforeach()
b3ed_install_notice("tree-sitter-markdown (block and inline)" tree-sitter-markdown.txt
  "${B3ED_GRAMMAR_markdown_DIR}/../LICENSE")
b3ed_install_notice("tree-sitter-xml" tree-sitter-xml.txt "${B3ED_GRAMMAR_xml_DIR}/../LICENSE")
endif()

if(WIN32)
  b3ed_install_notice("GCC runtime exception" GCC-runtime.txt "${PROJECT_SOURCE_DIR}/docs/GCC-RUNTIME-LICENSE.txt")
  b3ed_install_notice("MinGW-w64 runtime" MinGW-runtime.txt "${PROJECT_SOURCE_DIR}/docs/MINGW-RUNTIME-LICENSE.txt")
  b3ed_install_notice("winpthreads" winpthreads.txt "${PROJECT_SOURCE_DIR}/docs/WINPTHREADS-LICENSE.txt")
endif()

if(B3ED_BUILD_GUI)
  foreach(id dracula catppuccin nord one-dark)
    b3ed_install_notice("${id} palette" "theme-${id}.txt"
      "${PROJECT_SOURCE_DIR}/src/ui/themes/licenses/${id}.txt")
  endforeach()
  b3ed_install_notice("SDL3" SDL3.txt "${sdl3_SOURCE_DIR}/LICENSE.txt")
  b3ed_install_notice("SDL3 credits" SDL3-CREDITS.md "${sdl3_SOURCE_DIR}/CREDITS.md")
  b3ed_install_notice("SDL3 yuv2rgb" SDL3-yuv2rgb.txt "${sdl3_SOURCE_DIR}/src/video/yuv2rgb/LICENSE")
  b3ed_install_notice("FreeType licensing" FreeType.txt "${freetype_SOURCE_DIR}/LICENSE.TXT")
  b3ed_install_notice("FreeType License (FTL)" FreeType-FTL.txt "${freetype_SOURCE_DIR}/docs/FTL.TXT")
  b3ed_install_notice("FreeType BDF driver" FreeType-BDF.txt "${freetype_SOURCE_DIR}/src/bdf/README")
  b3ed_install_notice("FreeType PCF driver" FreeType-PCF.txt "${freetype_SOURCE_DIR}/src/pcf/README")
  b3ed_install_notice("HarfBuzz" HarfBuzz.txt "${harfbuzz_SOURCE_DIR}/COPYING")
  b3ed_install_notice("HarfBuzz Microsoft shaping data" HarfBuzz-Microsoft.txt "${harfbuzz_SOURCE_DIR}/src/ms-use/COPYING")
  b3ed_install_notice("Font Awesome Free Solid" Font-Awesome.txt
    "${PROJECT_SOURCE_DIR}/resources/fonts/FONT-AWESOME-LICENSE.txt")
  string(APPEND _b3ed_notices "\nThis product uses the FreeType Project (https://freetype.org).\nFreeType is used under the FTL; see FreeType-FTL.txt.\n")

  if(NOT WIN32)
  install(FILES "${PROJECT_SOURCE_DIR}/resources/app/org.b3ed.editor.desktop"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/applications" COMPONENT DesktopIntegration)
  install(FILES "${PROJECT_SOURCE_DIR}/resources/app/b3ed.svg"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
    RENAME org.b3ed.editor.svg COMPONENT DesktopIntegration)
  foreach(size 16 24 32 48 64 128 256 512)
    install(FILES "${PROJECT_SOURCE_DIR}/resources/app/png/${size}.png"
      DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps"
      RENAME org.b3ed.editor.png COMPONENT DesktopIntegration)
  endforeach()
  endif()
endif()

file(WRITE "${PROJECT_BINARY_DIR}/THIRD-PARTY-NOTICES.txt" "${_b3ed_notices}")
install(FILES "${PROJECT_BINARY_DIR}/THIRD-PARTY-NOTICES.txt"
  DESTINATION "${B3ED_INSTALL_LICENSEDIR}" COMPONENT Runtime)
