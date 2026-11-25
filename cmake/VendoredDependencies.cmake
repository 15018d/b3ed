# SPDX-License-Identifier: GPL-3.0-or-later
# Архивы исходников входят в репозиторий. FetchContent только проверяет SHA-256
# и распаковывает их в каталог сборки; сетевых источников и запасных загрузок нет.
include_guard(GLOBAL)
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

function(b3ed_declare_dependency name archive sha256)
  set(path "${PROJECT_SOURCE_DIR}/third_party/archives/${archive}")
  if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Missing bundled dependency: ${path}. Restore it from the b3ed source distribution.")
  endif()
  FetchContent_Declare(${name}
    URL "${path}"
    URL_HASH "SHA256=${sha256}"
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    ${ARGN})
endfunction()
