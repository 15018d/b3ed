# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The b3ed Authors
# Отдельные архивы официальных плагинов: не входят в базовую сборку и установку.
function(b3ed_package_plugin id)
  set(source "${PROJECT_SOURCE_DIR}/resources/plugins/${id}")
  set(stage "${PROJECT_BINARY_DIR}/plugin-packages/${id}")
  set(archive "${PROJECT_BINARY_DIR}/b3ed-plugin-${id}.zip")
  file(MAKE_DIRECTORY "${stage}")
  add_custom_target(b3ed_plugin_${id}
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${stage}/${id}"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${source}" "${stage}/${id}"
    COMMAND "${CMAKE_COMMAND}" -E copy "${PROJECT_SOURCE_DIR}/LICENSE" "${stage}/${id}/LICENSE"
    COMMAND "${CMAKE_COMMAND}" -E tar cf "${archive}" --format=zip "${id}"
    WORKING_DIRECTORY "${stage}"
    BYPRODUCTS "${archive}"
    COMMENT "Packaging optional plugin ${id}"
    VERBATIM)
endfunction()

b3ed_package_plugin(markdown)
